/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "dnd.h"
#include "slideshow.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>

#include <cairo.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include "gtest/gtest.h"

#include "accelerators.h"
#include "collect-io.h"
#include "collect.h"
#include "filedata.h"
#include "filefilter.h"
#include "fullscreen.h"
#include "histogram.h"
#include "image.h"
#include "layout-image.h"
#include "layout.h"
#include "options.h"
#include "pixbuf-renderer.h"
#include "renderer-tiles.h"
#include "slide-motion.h"
#include "slideshow-effects.h"
#include "view-file.h"

namespace
{

bool wait_until(const std::function<bool()> &predicate, gint64 timeout = 3000000)
{
	const gint64 deadline = g_get_monotonic_time() + timeout;
	do
		{
		while (g_main_context_iteration(nullptr, FALSE)) {}
		if (predicate()) return true;
		g_usleep(1000);
		}
	while (g_get_monotonic_time() < deadline);
	return false;
}

class SlideshowTransitions : public ::testing::TestWithParam<int>
{
protected:
	void SetUp() override
	{
		if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
		if (!options) options = conf_options_new();
		saved_slideshow = options->slideshow;
		saved_read_ahead = options->image.enable_read_ahead;
		saved_image_cache_max = options->image.image_cache_max;
		options->image.enable_read_ahead = FALSE;
		options->slideshow.delay = 1;
		options->slideshow.fit = FALSE;
		options->slideshow.repeat = TRUE;
		options->slideshow.random = FALSE;
		options->slideshow.transition = GTK_STACK_TRANSITION_TYPE_CROSSFADE;
		options->slideshow.transition_duration = 300;
		g_object_get(gtk_settings_get_default(), "gtk-enable-animations", &saved_animations, nullptr);
		g_object_set(gtk_settings_get_default(), "gtk-enable-animations", TRUE, nullptr);
		window = GTK_WINDOW(gtk_window_new());
		imd = image_new(FALSE);
		pr = PIXBUF_RENDERER(imd->pr);
		gtk_window_set_default_size(window, 120, 100);
		gtk_window_set_child(window, imd->widget);
		gtk_window_present(window);
		ASSERT_TRUE(wait_until([this]() { return gtk_widget_get_mapped(GTK_WIDGET(pr)); }));
	}

	void TearDown() override
	{
		if (!window) return;
		delete ss;
		gtk_window_destroy(window);
		if (layout) layout_free(layout);
		if (app)
			{
			g_application_set_default(previous_app);
			g_object_unref(app);
			}
		while (g_main_context_iteration(nullptr, FALSE)) {}
		g_object_set(gtk_settings_get_default(), "gtk-enable-animations", saved_animations, nullptr);
		options->slideshow = saved_slideshow;
		options->image.enable_read_ahead = saved_read_ahead;
		options->image.image_cache_max = saved_image_cache_max;
		if (directory)
			{
			g_autoptr(GDir) dir = g_dir_open(directory, 0, nullptr);
			while (const gchar *name = g_dir_read_name(dir))
				{
				g_autofree gchar *path = g_build_filename(directory, name, nullptr);
				g_unlink(path);
				}
			g_rmdir(directory);
			g_free(directory);
			}
	}

	[[nodiscard]] bool ready() const
	{
		return pr->pixbuf && !pr->loading && pr->complete && renderer_tiles_is_ready(pr->renderer);
	}

	void set_color(guint32 color)
	{
		g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 1200, 800);
		gdk_pixbuf_fill(pixels, color);
		pixbuf_renderer_set_pixbuf(pr, pixels, 0.0);
		ASSERT_TRUE(wait_until([this]() { return ready(); }));
	}

	guint32 view_pixel(gint x = 60, gint y = 50)
	{
		auto *snapshot = gtk_snapshot_new();
		GTK_WIDGET_GET_CLASS(imd->view)->snapshot(imd->view, snapshot);
		g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(snapshot);
		auto *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 120, 100);
		auto *cr = cairo_create(surface);
		gsk_render_node_draw(node, cr);
		cairo_destroy(cr);
		cairo_surface_flush(surface);
		const guint32 pixel = reinterpret_cast<guint32 *>(cairo_image_surface_get_data(surface))[(y * 120) + x];
		cairo_surface_destroy(surface);
		return pixel;
	}

	void start_show(bool recursive = false)
	{
		directory = g_dir_make_tmp("geeqie-slideshow-XXXXXX", nullptr);
		ASSERT_NE(directory, nullptr);
		GList *files = nullptr;
		for (gint i = 0; i < 3; ++i)
			{
			g_autofree gchar *name = g_strdup_printf("%d.png", i);
			g_autofree gchar *path = g_build_filename(directory, name, nullptr);
			g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, i % 2 ? 800 : 1200, i % 2 ? 1200 : 800);
			gdk_pixbuf_fill(pixels, i % 2 ? 0x0000ffff : 0xff0000ff);
			ASSERT_TRUE(gdk_pixbuf_save(pixels, path, "png", nullptr, nullptr));
			files = g_list_append(files, file_data_new_group(path));
			}
		// Image loading uses the current layout's animation options.
		filter_add_defaults();
		filter_rebuild();
		accel_map_load_merged();
		previous_app = g_application_get_default();
		static GtkApplication *test_app = nullptr;
		if (!test_app)
			{
			test_app = gtk_application_new("org.geeqie.CrossfadeTest", G_APPLICATION_NON_UNIQUE);
			ASSERT_TRUE(g_application_register(G_APPLICATION(test_app), nullptr, nullptr));
			}
		app = GTK_APPLICATION(g_object_ref(test_app));
		g_application_set_default(G_APPLICATION(app));
		const gchar *names[] = {"home_path", "startup_path", nullptr};
		g_autofree gchar *startup = g_strdup_printf("%d", STARTUP_PATH_HOME);
		const gchar *values[] = {directory, startup, nullptr};
		layout = layout_new_from_config(names, values, FALSE);
		std::function<GList *()> rescan;
		if (recursive)
			{
			rescan = [root = std::string(directory)]()
				{
				auto dir = FileData::new_dir(root.c_str());
				return filelist_recursive_full(dir, {SORT_NAME, TRUE, TRUE});
				};
			}
		ss = SlideShow::start_from_filelist(nullptr, imd, files, [this](SlideShow *) { ss = nullptr; }, rescan);
		ASSERT_NE(ss, nullptr);
		ss->pause_toggle();
		ASSERT_TRUE(wait_until([this]() { return ready(); }));
		EXPECT_FALSE(image_transition_active(imd));
		ss->pause_toggle();
	}

	CollectionData *start_collection_show()
	{
		start_show();
		if (!ss) return nullptr;
		g_autofree gchar *path = g_build_filename(directory, "show.gqv", nullptr);
		auto *cd = collection_new(path);
		for (GList *work = ss->filelist; work; work = work->next)
			{
			collection_add(cd, static_cast<FileData *>(work->data), FALSE);
			}
		collection_save(cd, path);
		delete ss;
		ss = SlideShow::start_from_collection_view(nullptr, imd, cd, [this](SlideShow *) { ss = nullptr; });
		if (ss) ss->pause_toggle();
		return cd;
	}

	GtkWindow *window = nullptr;
	LayoutWindow *layout = nullptr;
	GtkApplication *app = nullptr;
	GApplication *previous_app = nullptr;
	ImageWindow *imd = nullptr;
	PixbufRenderer *pr = nullptr;
	SlideShow *ss = nullptr;
	gchar *directory = nullptr;
	decltype(options->slideshow) saved_slideshow{};
	decltype(options->image.image_cache_max) saved_image_cache_max{};
	gboolean saved_read_ahead = FALSE;
	gboolean saved_animations = TRUE;
};

TEST_F(SlideshowTransitions, BlurredBackgroundOnlyAffectsUnusedSpaceDuringSlideshow)
{
	options->slideshow.blurred_background = FALSE;
	ASSERT_NO_FATAL_FAILURE(start_show());
	ss->pause_toggle();
	image_zoom_set(imd, 0.0);
	ASSERT_TRUE(wait_until([this]() { return ready(); }));
	SCOPED_TRACE(::testing::Message() << "viewport=" << pr->viewport_width << "x" << pr->viewport_height
	    << "; offset=" << pr->x_offset << "," << pr->y_offset << "; zoom=" << pr->zoom);
	const guint32 solid = view_pixel(60, 2);
	EXPECT_EQ(view_pixel(), 0xffff0000U);
	options->slideshow.blurred_background = TRUE;
	image_options_sync();
	ASSERT_TRUE(wait_until([this, solid]() { return view_pixel(60, 2) != solid; }));
	const guint32 background = view_pixel(60, 2);
	EXPECT_NE(background, solid);
	EXPECT_GT((background >> 16) & 255, 40U);
	EXPECT_LT((background >> 16) & 255, 200U);
	EXPECT_EQ(background & 0xffff, 0U);
	EXPECT_EQ(view_pixel(), 0xffff0000U);

	ss->next();
	ASSERT_TRUE(wait_until([this]() { return ready(); }));
	image_zoom_set(imd, 0.0);
	ASSERT_TRUE(wait_until([this]() { return ready(); }));
	const guint32 next_background = view_pixel(2, 50);
	EXPECT_GT(next_background & 255, 40U);
	EXPECT_LT(next_background & 255, 200U);
	EXPECT_EQ(next_background & 0xffff00, 0U);
	EXPECT_EQ(view_pixel(), 0xff0000ffU);
	delete ss;
	EXPECT_FALSE(pr->slideshow_active);
	EXPECT_EQ(view_pixel(2, 50), solid);
}

namespace
{

constexpr graphene_size_t motion_image{1200, 800};
constexpr graphene_size_t motion_viewport{1600, 900};

double motion_scale(const SlideMotion &motion)
{
	return motion.pose(motion_image, motion_viewport).scale;
}

/** Transform a point of the image as GTK does */
graphene_point_t motion_transform(const SlideMotion &motion, double x, double y)
{
	graphene_rect_t image;
	graphene_rect_init(&image, 0, 0, motion_image.width, motion_image.height);
	auto *snapshot = gtk_snapshot_new();
	motion.save_and_apply(snapshot, image, motion_viewport);
	const GdkRGBA color{1, 0, 0, 1};
	gtk_snapshot_append_color(snapshot, &color, &image);
	gtk_snapshot_restore(snapshot);
	g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(snapshot);
	graphene_matrix_t matrix;
	graphene_matrix_init_identity(&matrix);
	if (gsk_render_node_get_node_type(node) == GSK_TRANSFORM_NODE)
		{
		gsk_transform_to_matrix(gsk_transform_node_get_transform(node), &matrix);
		}
	graphene_vec4_t point;
	graphene_vec4_init(&point, x, y, 0, 1);
	graphene_matrix_transform_vec4(&matrix, &point, &point);
	const float w = graphene_vec4_get_w(&point);
	return {graphene_vec4_get_x(&point) / w, graphene_vec4_get_y(&point) / w};
}

} // namespace

TEST(SlideMotionTest, MovesSteadilyThenSlowsDown)
{
	SlideMotionSettings settings;
	settings.zoom = SLIDE_MOTION_ZOOM_IN;
	settings.zoom_strength = 10;
	settings.pan = false;
	auto motion = SlideMotion::create(settings, 1, false, 1000);
	EXPECT_DOUBLE_EQ(motion.to.x, 0);
	EXPECT_DOUBLE_EQ(motion.to.y, 0);
	EXPECT_DOUBLE_EQ(motion_scale(motion), 1.0);
	motion.advance(5000);
	EXPECT_DOUBLE_EQ(motion_scale(motion), 1.0) << "The first frame only starts the clock";
	motion.advance(5400);
	EXPECT_NEAR(motion_scale(motion), 1.03, 1e-9);
	motion.paused = true;
	motion.advance(5900);
	EXPECT_NEAR(motion_scale(motion), 1.03, 1e-9);
	motion.paused = false;
	motion.advance(6300);
	EXPECT_NEAR(motion_scale(motion), 1.06, 1e-9) << "Time spent paused must not be caught up";
	motion.advance(6500);
	EXPECT_NEAR(motion_scale(motion), 1.075, 1e-9);
	EXPECT_FALSE(motion.finished());
	// The image is still visible if the next one loads slowly.
	motion.advance(6501);
	EXPECT_NEAR(motion_scale(motion) - 1.075, 0.000075, 1e-6) << "No abrupt change of speed";
	const double late = motion_scale(motion);
	motion.advance(6900);
	EXPECT_GT(motion_scale(motion), late + 0.005);
	EXPECT_LT(motion_scale(motion), 1.10);
	motion.advance(100000);
	EXPECT_NEAR(motion_scale(motion), 1.10, 1e-4);
	EXPECT_TRUE(motion.finished());
}

TEST(SlideMotionTest, FilledEdgesNeverUncoverBackground)
{
	SlideMotionSettings settings;
	settings.zoom = SLIDE_MOTION_RANDOM;
	settings.zoom_strength = 1000;
	settings.glide = settings.tilt = settings.tilt_3d = true;
	settings.glide_strength = settings.tilt_angle = settings.tilt_3d_angle = 1000;
	bool seen[4] = {};
	for (guint32 seed = 0; seed < 300; ++seed)
		{
		settings.combine = seed % 3 == 0;
		auto motion = SlideMotion::create(settings, seed, seed % 2 == 0, 1000);
		seen[0] |= motion.from.scale != motion.to.scale;
		seen[1] |= motion.from.scale == motion.to.scale && (motion.from.x != motion.to.x || motion.from.y != motion.to.y);
		seen[2] |= motion.from.roll != motion.to.roll;
		seen[3] |= motion.from.yaw != motion.to.yaw;
		EXPECT_LE(std::max(std::abs(motion.from.roll), std::abs(motion.to.roll)), SLIDE_MOTION_TILT_MAX) << "Strength must be limited";
		for (const gint64 elapsed : {0, 300, 700, 1000, 5000})
			{
			motion.elapsed = elapsed;
			// Use the transformation by GTK, and check that every corner of
			// the normal position is inside of the transformed edges.
			const graphene_point_t quad[] = {motion_transform(motion, 0, 0), motion_transform(motion, motion_image.width, 0),
			                                 motion_transform(motion, motion_image.width, motion_image.height), motion_transform(motion, 0, motion_image.height)};
			for (const double x : {0.0F, motion_image.width})
				for (const double y : {0.0F, motion_image.height})
					for (int i = 0; i < 4; ++i)
						{
						const auto &a = quad[i];
						const auto &b = quad[(i + 1) % 4];
						const double length = std::hypot(b.x - a.x, b.y - a.y);
						const double inside = (((b.x - a.x) * (y - a.y)) - ((b.y - a.y) * (x - a.x))) / length;
						EXPECT_GT(inside, -0.05) << "seed " << seed << " elapsed " << elapsed;
						}
			}
		}
	for (const bool effect : seen) EXPECT_TRUE(effect);
}

TEST(SlideMotionTest, DisplayedImageStartsAtRest)
{
	SlideMotionSettings settings;
	settings.zoom = SLIDE_MOTION_ZOOM_OUT;
	settings.glide = settings.tilt = settings.tilt_3d = settings.combine = true;
	const auto motion = SlideMotion::create(settings, 7, true, 1000);
	const auto pose = motion.pose(motion_image, motion_viewport);
	EXPECT_DOUBLE_EQ(pose.scale, 1.0);
	EXPECT_DOUBLE_EQ(pose.x, 0);
	EXPECT_FALSE(pose.rotated());
	EXPECT_NE(motion.to.roll, 0);
}

TEST(SlideMotionTest, WholeImageMayBeTiltedWithinTheView)
{
	SlideMotionSettings settings;
	settings.fill = false;
	settings.combine = true;
	settings.glide = settings.tilt = settings.tilt_3d = true;
	int tilted = 0;
	for (const auto mode : {SLIDE_MOTION_ZOOM_OUT, SLIDE_MOTION_ZOOM_IN, SLIDE_MOTION_NONE})
		for (const int angle : {1, 5, 10})
			for (guint32 seed = 0; seed < 60; ++seed)
				{
				SCOPED_TRACE(::testing::Message() << mode << " " << angle << " " << seed);
				settings.zoom = mode;
				settings.tilt_angle = angle;
				settings.tilt_3d_angle = angle * 2;
				settings.glide_strength = angle;
				auto motion = SlideMotion::create(settings, seed, false, 1000, 800);
				const bool out = mode == SLIDE_MOTION_ZOOM_OUT;
				motion.elapsed = out ? 800 : 0;
				const auto pose = motion.pose(motion_image, motion_viewport);
				if (pose.roll != 0) ++tilted;
				const double left = (motion_viewport.width - motion_image.width) / 2;
				const double top = (motion_viewport.height - motion_image.height) / 2;
				for (const double x : {0.0F, motion_image.width})
					for (const double y : {0.0F, motion_image.height})
						{
						const auto corner = motion_transform(motion, x, y);
						EXPECT_GT(corner.x + left, -1);
						EXPECT_LT(corner.x + left, motion_viewport.width + 1);
						EXPECT_GT(corner.y + top, -1);
						EXPECT_LT(corner.y + top, motion_viewport.height + 1);
						}
				if (mode == SLIDE_MOTION_NONE) continue;
				motion.elapsed = out ? 0 : 1000000;
				EXPECT_GT(motion.pose(motion_image, motion_viewport).scale, pose.scale + 0.05);
				}
	EXPECT_GT(tilted, 200);
}

TEST(SlideMotionTest, ZoomOutEndsWithWholeImage)
{
	SlideMotionSettings settings;
	settings.glide = settings.tilt = settings.tilt_3d = true;
	settings.tilt_angle = 5;
	settings.tilt_3d_angle = 10;
		for (const auto mode : {SLIDE_MOTION_ZOOM_OUT, SLIDE_MOTION_ZOOM_IN})
			for (guint32 seed = 0; seed < 100; ++seed)
				{
				SCOPED_TRACE(seed);
				settings.zoom = mode;
				settings.combine = true;
				auto motion = SlideMotion::create(settings, seed, false, 1000, 800);
				const bool out = mode == SLIDE_MOTION_ZOOM_OUT;
				motion.elapsed = out ? 800 : 0;
				const auto whole = motion.pose(motion_image, motion_viewport);
				EXPECT_NEAR(whole.scale, 1.0, 1e-9);
				EXPECT_DOUBLE_EQ(whole.x, 0);
				EXPECT_DOUBLE_EQ(whole.y, 0);
				EXPECT_FALSE(whole.rotated());
				EXPECT_EQ(motion.finished(), out);

				motion.elapsed = out ? 0 : 800;
				const auto enlarged = motion.pose(motion_image, motion_viewport);
				EXPECT_GT(enlarged.scale, 1.04);
				EXPECT_NE(enlarged.roll, 0);
				EXPECT_NE(enlarged.yaw, 0);

				// The size changes smoothly in one direction.
				double previous = enlarged.scale;
				double previous_step = 0;
				for (int elapsed = 8; out && elapsed <= 1000; elapsed += 8)
					{
					motion.elapsed = elapsed;
					const double scale = motion.pose(motion_image, motion_viewport).scale;
					const double step = previous - scale;
					EXPECT_GE(step, -1e-9) << elapsed;
					if (elapsed > 8)
						{
						EXPECT_NEAR(step, previous_step, 0.001) << elapsed;
						}
					previous_step = step;
					previous = scale;
					}
				}
}

TEST(SlideMotionTest, ChangedSettingsKeepDirections)
{
	SlideMotionSettings settings;
	settings.tilt = settings.glide = settings.combine = true;
	const auto before = SlideMotion::create(settings, 42, false, 1000);
	settings.tilt_angle = 4;
	const auto after = SlideMotion::create(settings, 42, false, 1000);
	EXPECT_DOUBLE_EQ(after.from.roll, before.from.roll * 2);
	EXPECT_DOUBLE_EQ(after.to.roll, before.to.roll * 2);
	EXPECT_DOUBLE_EQ(after.from.x, before.from.x);
	EXPECT_DOUBLE_EQ(after.from.y, before.from.y);
}

TEST(SlideMotionTest, FramesLeaveTimeForBackgroundWork)
{
	auto *context = g_main_context_default();
	while (g_main_context_iteration(context, FALSE)) {}

	SlideMotionPacer pacer;
	EXPECT_TRUE(pacer.may_draw());

	bool worked = false;
	g_idle_add_full(G_PRIORITY_LOW, [](gpointer data) -> gboolean
		{
		*static_cast<bool *>(data) = true;
		return G_SOURCE_REMOVE;
		}, &worked, nullptr);
	pacer.frame_queued();
	EXPECT_FALSE(pacer.may_draw());
	while (!pacer.may_draw()) g_main_context_iteration(context, TRUE);
	EXPECT_TRUE(worked) << "Low priority work must run before the next frame";

	// Work that never finishes must not stop the animation either.
	const guint busy = g_idle_add([](gpointer) -> gboolean { return G_SOURCE_CONTINUE; }, nullptr);
	pacer.frame_queued();
	const gint64 start = g_get_monotonic_time();
	while (!pacer.may_draw() && g_get_monotonic_time() - start < G_USEC_PER_SEC) g_main_context_iteration(context, FALSE);
	EXPECT_TRUE(pacer.may_draw());
	EXPECT_GE(g_get_monotonic_time() - start, 40000);
	g_source_remove(busy);
}

TEST_F(SlideshowTransitions, MotionIsOffByDefault)
{
	static const ConfOptions *defaults = conf_options_new();
	EXPECT_EQ(defaults->slideshow.motion, SLIDE_MOTION_NONE);
	EXPECT_FALSE(defaults->slideshow.motion_glide);
	EXPECT_FALSE(defaults->slideshow.motion_tilt);
	EXPECT_FALSE(defaults->slideshow.motion_tilt_3d);
	options->slideshow.motion = SLIDE_MOTION_NONE;
	ASSERT_NO_FATAL_FAILURE(start_show());
	EXPECT_EQ(pr->motion, nullptr);
}

namespace
{

GtkWindow *effects_window()
{
	auto *windows = gtk_window_get_toplevels();
	for (guint i = 0; i < g_list_model_get_n_items(windows); ++i)
		{
		g_autoptr(GtkWindow) window = GTK_WINDOW(g_list_model_get_item(windows, i));
		if (g_strcmp0(gtk_window_get_title(window), "Slideshow effects") == 0) return window;
		}
	return nullptr;
}

/** Find a button by its text without the mnemonic, or a slider by position */
GtkWidget *effects_widget(GtkWidget *parent, GType type, const char *text, int &index)
{
	for (auto *child = gtk_widget_get_first_child(parent); child; child = gtk_widget_get_next_sibling(child))
		{
		if (G_TYPE_CHECK_INSTANCE_TYPE(child, type))
			{
			const char *label = GTK_IS_CHECK_BUTTON(child) ? gtk_check_button_get_label(GTK_CHECK_BUTTON(child))
			                  : GTK_IS_BUTTON(child) ? gtk_button_get_label(GTK_BUTTON(child)) : nullptr;
			if (text ? g_strcmp0(label, text) == 0 : index-- == 0) return child;
			}
		if (auto *found = effects_widget(child, type, text, index)) return found;
		}
	return nullptr;
}

GtkWidget *effects_widget(GType type, const char *text, int index = 0)
{
	auto *window = effects_window();
	return window ? effects_widget(GTK_WIDGET(window), type, text, index) : nullptr;
}

} // namespace

TEST_F(SlideshowTransitions, EffectsWindowChangesTheDisplayedSlide)
{
	options->slideshow = std::unique_ptr<ConfOptions, decltype(&g_free)>(conf_options_new(), g_free)->slideshow;
	ASSERT_NO_FATAL_FAILURE(start_show());
	delete ss;
	options->slideshow.delay = 600;
	ASSERT_TRUE(wait_until([this]() { return image_get_fd(layout->image) != nullptr; }));
	layout_image_slideshow_start(layout);
	ASSERT_NE(layout->slideshow, nullptr);
	auto *renderer = PIXBUF_RENDERER(layout->image->pr);
	EXPECT_EQ(renderer->motion, nullptr);

	slideshow_effects_show(layout);
	auto *window = effects_window();
	ASSERT_NE(window, nullptr);
	EXPECT_EQ(gtk_window_get_transient_for(window), GTK_WINDOW(layout->window));
	slideshow_effects_show(layout);
	EXPECT_EQ(effects_window(), window) << "Only one window";

	auto *tilt = effects_widget(GTK_TYPE_CHECK_BUTTON, "_Tilt");
	auto *tilt_angle = effects_widget(GTK_TYPE_SCALE, nullptr, 3);
	ASSERT_TRUE(tilt && tilt_angle);
	EXPECT_FALSE(gtk_widget_get_sensitive(tilt_angle));
	gtk_check_button_set_active(GTK_CHECK_BUTTON(tilt), TRUE);
	EXPECT_TRUE(options->slideshow.motion_tilt);
	EXPECT_TRUE(gtk_widget_get_sensitive(tilt_angle));
	ASSERT_NE(renderer->motion, nullptr);
	const double before = renderer->motion->to.roll;
	EXPECT_DOUBLE_EQ(std::abs(before), 2);
	gtk_range_set_value(GTK_RANGE(tilt_angle), 8);
	EXPECT_EQ(options->slideshow.motion_tilt_angle, 8);
	ASSERT_NE(renderer->motion, nullptr);
	EXPECT_DOUBLE_EQ(renderer->motion->to.roll, before * 4) << "Same direction with the new strength";

	// The display time does not affect the movement of this slide.
	const auto *motion = renderer->motion;
	gtk_range_set_value(GTK_RANGE(effects_widget(GTK_TYPE_SCALE, nullptr, 5)), 200);
	EXPECT_EQ(options->slideshow.delay, 200);
	EXPECT_EQ(renderer->motion, motion);

	g_signal_emit_by_name(effects_widget(GTK_TYPE_BUTTON, "_Lively"), "clicked");
	EXPECT_EQ(options->slideshow.motion, SLIDE_MOTION_RANDOM);
	EXPECT_TRUE(options->slideshow.motion_glide && options->slideshow.motion_tilt_3d);
	g_signal_emit_by_name(effects_widget(GTK_TYPE_BUTTON, "_Off"), "clicked");
	EXPECT_EQ(options->slideshow.motion, SLIDE_MOTION_NONE);
	EXPECT_EQ(options->slideshow.motion_strength, 15) << "Off keeps the strengths";
	EXPECT_EQ(renderer->motion, nullptr);
	options->slideshow.repeat = TRUE;
	g_signal_emit_by_name(effects_widget(GTK_TYPE_BUTTON, "_Reset"), "clicked");
	EXPECT_EQ(options->slideshow.motion_strength, 8);
	EXPECT_TRUE(options->slideshow.repeat) << "Not shown in this window";

	auto *shown = image_get_fd(layout->image);
	g_signal_emit_by_name(effects_widget(GTK_TYPE_BUTTON, "_Next image"), "clicked");
	ASSERT_NE(layout->slideshow, nullptr);
	EXPECT_NE(image_get_fd(layout->image), shown);

	layout_image_full_screen_start(layout);
	EXPECT_EQ(gtk_window_get_transient_for(window), GTK_WINDOW(layout->full_screen->window));
	layout_image_full_screen_stop(layout);
	EXPECT_EQ(gtk_window_get_transient_for(window), GTK_WINDOW(layout->window));

	gtk_window_close(window);
	EXPECT_TRUE(wait_until([]() { return effects_window() == nullptr; }));
	layout_image_slideshow_stop(layout);
}

TEST_F(SlideshowTransitions, MotionScalesImageOverStillBackground)
{
	options->slideshow.motion = SLIDE_MOTION_ZOOM_IN;
	options->slideshow.motion_strength = 20;
	options->slideshow.motion_pan = FALSE;
	ASSERT_NO_FATAL_FAILURE(start_show());
	ss->pause_toggle();
	image_zoom_set(imd, 0.0);
	ASSERT_TRUE(wait_until([this]() { return ready(); }));
	ASSERT_NE(pr->motion, nullptr);
	EXPECT_TRUE(pr->motion->paused);

	// The 120x80 image starts at y=10, and at y=2 when it is enlarged by 20%.
	pr->motion->elapsed = 0;
	const guint32 background = view_pixel(60, 5);
	EXPECT_NE(background, 0xffff0000U);
	EXPECT_EQ(view_pixel(), 0xffff0000U);
	pr->motion->elapsed = pr->motion->duration * 4;
	gtk_widget_queue_draw(GTK_WIDGET(pr));
	EXPECT_TRUE(wait_until([this]() { return view_pixel(60, 5) == 0xffff0000U; }));
	EXPECT_EQ(view_pixel(60, 0), background);

	delete ss;
	EXPECT_EQ(pr->motion, nullptr);
	EXPECT_TRUE(wait_until([this, background]() { return view_pixel(60, 5) == background; }));
}

TEST_F(SlideshowTransitions, PhotoSizeEnlargesSmallImagesOnlyDuringSlideshow)
{
	options->slideshow.fit = TRUE;
	options->slideshow.fit_size = 80;
	ASSERT_NO_FATAL_FAILURE(start_show());
	ss->pause_toggle();
	EXPECT_EQ(image_zoom_get_default(imd), 0.0);
	for (const gint size : {30, 3000})
		{
		SCOPED_TRACE(size);
		g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, size, size);
		gdk_pixbuf_fill(pixels, 0x00ff00ff);
		pixbuf_renderer_set_pixbuf(pr, pixels, 0.0);
		EXPECT_NEAR(pr->height, pr->viewport_height * 0.8, 1);
		EXPECT_NEAR(pr->width, pr->height, 1);
		}
	options->slideshow.fit_size = 60;
	ss->update_motion();
	EXPECT_NEAR(pr->height, pr->viewport_height * 0.6, 1);

	g_autoptr(GdkPixbuf) small = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 30, 30);
	gdk_pixbuf_fill(small, 0x00ff00ff);
	pixbuf_renderer_set_pixbuf(pr, small, 0.0);
	delete ss;
	EXPECT_EQ(pr->slideshow_fit, 0);
	EXPECT_LE(pr->height, 30) << "Normal size after the slideshow";
}

TEST(DragFiles, WindowsFormat)
{
	g_autoptr(FileDataList) list = g_list_append(nullptr, file_data_new_simple("/a/ü.png"));
	list = g_list_append(list, file_data_new_simple("/b.jpg"));
	g_autoptr(GBytes) bytes = dnd_windows_file_drop(list);
	gsize size;
	const auto *data = static_cast<const guint8 *>(g_bytes_get_data(bytes, &size));
	const char16_t names[] = u"\\a\\\u00fc.png\0\\b.jpg\0";
	ASSERT_EQ(size, 20 + sizeof(names));
	EXPECT_EQ(data[0], 20);
	EXPECT_EQ(data[16], 1) << "UTF-16";
	EXPECT_EQ(memcmp(data + 20, names, sizeof(names)), 0);
}

TEST_F(SlideshowTransitions, MotionRunsAndPausesWithSlideshow)
{
	options->slideshow.motion = SLIDE_MOTION_ZOOM_IN;
	ASSERT_NO_FATAL_FAILURE(start_show());
	options->slideshow.delay = 100;
	ss->next();
	ASSERT_NE(pr->motion, nullptr);
	ASSERT_TRUE(wait_until([this]() { return pr->motion->elapsed > 0; }));
	ss->pause_toggle();
	const gint64 elapsed = pr->motion->elapsed;
	wait_until([]() { return false; }, 100000);
	EXPECT_EQ(pr->motion->elapsed, elapsed);
	ss->pause_toggle();
	EXPECT_TRUE(wait_until([this, elapsed]() { return pr->motion->elapsed > elapsed; }));
}

TEST_F(SlideshowTransitions, OutgoingImageKeepsMovingDuringTransition)
{
	options->slideshow.motion = SLIDE_MOTION_ZOOM_IN;
	options->slideshow.transition_duration = 1000;
	ASSERT_NO_FATAL_FAILURE(start_show());
	ASSERT_TRUE(wait_until([this]() { return pr->fade_image != nullptr; }));
	g_autoptr(GdkPaintable) previous = GDK_PAINTABLE(g_object_ref(pr->fade_image));
	// The left edge of the image moves outwards, measured without the fade.
	const auto drawing = [&previous]()
		{
		auto *snapshot = gtk_snapshot_new();
		gdk_paintable_snapshot(previous, snapshot, 120, 100);
		g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(snapshot);
		g_autoptr(GBytes) bytes = gsk_render_node_serialize(node);
		return std::string(static_cast<const char *>(g_bytes_get_data(bytes, nullptr)), g_bytes_get_size(bytes));
		};
	const std::string first = drawing();
	EXPECT_TRUE(wait_until([&drawing, &first]() { return drawing() != first; }, 900000));
	EXPECT_NE(pr->fade_image, nullptr);
}

TEST_F(SlideshowTransitions, CrossfadeBlendsImagesAndBorders)
{
	ASSERT_NO_FATAL_FAILURE(set_color(0xff0000ff));
	const guint32 border = view_pixel(60, 3);
	g_autoptr(GdkPaintable) previous = image_transition_capture(imd);
	ASSERT_NE(previous, nullptr);
	// The previous image is wide and the new one is tall, so that both have borders.
	g_autoptr(GdkPixbuf) tall = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 400, 1200);
	gdk_pixbuf_fill(tall, 0x0000ffff);
	pixbuf_renderer_set_pixbuf(pr, tall, 0.0);
	ASSERT_TRUE(wait_until([this]() { return ready(); }));

	pixbuf_renderer_fade_from(pr, previous, 1000);
	pr->fade_opacity = 0.25;
	const auto near = [](guint32 pixel, guint32 from, guint32 to)
		{
		for (int shift : {0, 8, 16})
			{
			const double expected = (0.25 * ((from >> shift) & 0xff)) + (0.75 * ((to >> shift) & 0xff));
			if (std::abs(expected - ((pixel >> shift) & 0xff)) > 3) return false;
			}
		return true;
		};
	EXPECT_TRUE(near(view_pixel(60, 50), 0xffff0000U, 0xff0000ffU)) << "image over image";
	EXPECT_TRUE(near(view_pixel(5, 50), 0xffff0000U, border)) << "image over border";
	EXPECT_TRUE(near(view_pixel(60, 3), border, 0xff0000ffU)) << "border over image";
	EXPECT_TRUE(near(view_pixel(5, 3), border, border)) << "border over border";

	pixbuf_renderer_fade_from(pr, nullptr, 0);
	EXPECT_EQ(pr->fade_image, nullptr);
	EXPECT_EQ(view_pixel(), 0xff0000ffU);
}

TEST_F(SlideshowTransitions, ReversingPreservesPauseAndChangesAutomaticDirection)
{
	ASSERT_NO_FATAL_FAILURE(start_show());
	options->slideshow.delay = 5;
	ss->pause_toggle();
	ss->next();
	ASSERT_TRUE(wait_until([this]() { return ready(); }));
	FileDataRef middle(ss->slide_fd);
	layout->slideshow = ss;
	const bool activated = gtk_widget_activate_action(layout->window, "win.main-win-slideshow-reverse", nullptr);
	layout->slideshow = nullptr;
	ASSERT_TRUE(activated);
	EXPECT_TRUE(ss->paused);
	EXPECT_TRUE(ss->reversed);
	EXPECT_EQ(ss->slide_fd, *middle);
	ss->pause_toggle();
	ASSERT_TRUE(wait_until([this]() { return ss && ss->slide_fd->name[0] == '0'; }));
	ss->pause_toggle();
	ss->reverse_toggle();
	EXPECT_TRUE(ss->paused);
	EXPECT_FALSE(ss->reversed);
	ss->pause_toggle();
	ASSERT_TRUE(wait_until([this, &middle]() { return ss && ss->slide_fd == *middle; }));
	ss->pause_toggle();
	ss->prev();
	EXPECT_FALSE(ss->reversed);
}

TEST_F(SlideshowTransitions, ReverseRepeatWrapsAndKeepsHistoryAtTheLastImage)
{
	ASSERT_NO_FATAL_FAILURE(start_show());
	options->slideshow.delay = 5;
	ss->pause_toggle();
	ss->next();
	ss->next();
	ASSERT_EQ(ss->slide_fd->name[0], '2');
	ss->prev();
	ASSERT_EQ(ss->slide_fd->name[0], '1');
	ss->prev();
	ASSERT_EQ(ss->slide_fd->name[0], '0');
	ss->reverse_toggle();
	ss->pause_toggle();
	ASSERT_TRUE(wait_until([this]() { return ss && ss->slide_fd->name[0] == '2'; }));
	ss->pause_toggle();
	ss->prev();
	EXPECT_EQ(ss->slide_fd->name[0], '1');
}

TEST_F(SlideshowTransitions, ReverseWithoutRepeatStopsAtTheFirstImage)
{
	ASSERT_NO_FATAL_FAILURE(start_show());
	ss->pause_toggle();
	ss->next();
	options->slideshow.repeat = FALSE;
	ss->reverse_toggle();
	ss->pause_toggle();
	ASSERT_TRUE(wait_until([this]() { return ss == nullptr; }));
	EXPECT_EQ(image_get_fd(imd)->name[0], '0');
}

TEST_F(SlideshowTransitions, ReverseRepeatRescansFolder)
{
	ASSERT_NO_FATAL_FAILURE(start_show(true));
	ss->pause_toggle();
	g_autofree gchar *path = g_build_filename(directory, "3.png", nullptr);
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 8, 8);
	gdk_pixbuf_fill(pixels, 0x00ff00ff);
	ASSERT_TRUE(gdk_pixbuf_save(pixels, path, "png", nullptr, nullptr));
	ss->reverse_toggle();
	ss->pause_toggle();
	ASSERT_TRUE(wait_until([this]() { return ss && ss->slide_count == 4; }));
	ss->pause_toggle();
	EXPECT_STREQ(ss->slide_fd->path, path);
}

TEST_F(SlideshowTransitions, SpeedKeysWorkWithImageFocusAndFullscreen)
{
	g_autofree gchar *xdotool = g_find_program_in_path("xdotool");
	if (!xdotool || !g_getenv("DISPLAY")) GTEST_SKIP() << "Requires xdotool and X11";
	ASSERT_NO_FATAL_FAILURE(start_show());
	ss->pause_toggle();
	for (bool fullscreen : {false, true})
		{
		SCOPED_TRACE(fullscreen);
		if (fullscreen) layout_image_full_screen_start(layout);
		auto *target = fullscreen ? layout->full_screen->window : layout->window;
		auto *image = fullscreen ? layout->full_screen->imd : layout->image;
		gtk_window_set_title(GTK_WINDOW(target), "Geeqie slideshow speed keys test");
		gtk_window_present(GTK_WINDOW(target));
		ASSERT_TRUE(wait_until([target]() { return gtk_widget_get_mapped(target); }));
		gtk_widget_grab_focus(image->pr);
		options->slideshow.delay = 20;
		for (const gchar *key : {"ctrl+shift+Next", "ctrl+shift+Prior"})
			{
			const gchar *args[] = {xdotool, "search", "--name", "^Geeqie slideshow speed keys test$",
			                       "windowfocus", "--sync", "key", "--clearmodifiers", key, nullptr};
			gint status = 0;
			ASSERT_TRUE(g_spawn_sync(nullptr, const_cast<gchar **>(args), nullptr, G_SPAWN_DEFAULT,
			                         nullptr, nullptr, nullptr, nullptr, &status, nullptr));
			ASSERT_TRUE(g_spawn_check_wait_status(status, nullptr));
			const gint expected = g_str_equal(key, "ctrl+shift+Next") ? 15 : 20;
			ASSERT_TRUE(wait_until([expected]() { return options->slideshow.delay == expected; }));
			}
		if (fullscreen) layout_image_full_screen_stop(layout);
		}
}

TEST_F(SlideshowTransitions, ClosingWindowStopsItsSlideshow)
{
	ASSERT_NO_FATAL_FAILURE(start_show());
	delete ss;
	GList *files = nullptr;
	for (const gchar *name : {"0.png", "1.png"})
		{
		g_autofree gchar *path = g_build_filename(directory, name, nullptr);
		files = g_list_append(files, file_data_new_group(path));
		}
	for (const bool fullscreen : {false, true})
		{
		auto *other = layout_new_from_default();
		ASSERT_NE(other, nullptr);
		layout_image_slideshow_start_from_list(other, filelist_copy(files), nullptr);
		ASSERT_NE(other->slideshow, nullptr);
		if (fullscreen) layout_image_full_screen_start(other);

		const guint timer = other->slideshow->timeout_id;
		ASSERT_NE(g_main_context_find_source_by_id(nullptr, timer), nullptr);
		layout_free(other);
		EXPECT_EQ(g_main_context_find_source_by_id(nullptr, timer), nullptr);
		}
	file_data_list_free(files);
}

TEST_F(SlideshowTransitions, RecursiveRepeatRescansBeforeStartingNextCycle)
{
	ASSERT_NO_FATAL_FAILURE(start_show(true));
	ss->pause_toggle();
	ss->next();
	ss->next();
	ASSERT_TRUE(ss->list.empty());
	g_autofree gchar *old = g_build_filename(directory, "0.png", nullptr);
	ASSERT_EQ(g_unlink(old), 0);
	g_autofree gchar *subdir = g_build_filename(directory, "new-folder", nullptr);
	ASSERT_EQ(g_mkdir(subdir, 0700), 0);
	g_autofree gchar *added = g_build_filename(subdir, "added.png", nullptr);
	g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 8, 8);
	gdk_pixbuf_fill(pixels, 0x00ff00ff);
	ASSERT_TRUE(gdk_pixbuf_save(pixels, added, "png", nullptr, nullptr));
	// The old list remains intact during the final slide's display delay.
	EXPECT_EQ(ss->slide_count, 3U);
	ss->next();
	ASSERT_NE(ss, nullptr);
	EXPECT_EQ(ss->slide_count, 3U);
	bool found = false;
	for (GList *work = ss->filelist; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);
		EXPECT_STRNE(fd->path, old);
		if (g_strcmp0(fd->path, added) == 0) found = true;
		}
	EXPECT_TRUE(found);
	g_unlink(added);
	g_rmdir(subdir);
}

TEST_F(SlideshowTransitions, RecursiveRepeatStopsWhenFolderBecomesEmpty)
{
	ASSERT_NO_FATAL_FAILURE(start_show(true));
	ss->pause_toggle();
	ss->next();
	ss->next();
	for (int i = 0; i < 3; ++i)
		{
		g_autofree gchar *path = g_strdup_printf("%s/%d.png", directory, i);
		ASSERT_EQ(g_unlink(path), 0);
		}
	ss->next();
	EXPECT_EQ(ss, nullptr);
}

TEST_F(SlideshowTransitions, CollectionViewSlideshowKeepsVirtualFolder)
{
	g_autoptr(CollectionData) cd = start_collection_show();
	ASSERT_NE(cd, nullptr);
	ASSERT_TRUE(layout_set_collection(layout, cd));
	layout_select_none(layout);
	layout_image_slideshow_start(layout);
	ASSERT_NE(layout->slideshow, nullptr);
	layout->slideshow->pause_toggle();
	EXPECT_TRUE(static_cast<bool>(layout->slideshow->rescan));
	layout->slideshow->next();
	EXPECT_EQ(layout->vf->collection, cd);
	EXPECT_TRUE(layout->slideshow->should_continue());
	layout_image_slideshow_stop(layout);
}

TEST_F(SlideshowTransitions, CollectionRepeatReloadsSavedMembers)
{
	g_autoptr(CollectionData) cd = start_collection_show();
	ASSERT_NE(ss, nullptr);
	ss->next();
	ss->next();
	ASSERT_TRUE(ss->list.empty());
	g_autofree gchar *third = g_build_filename(directory, "2.png", nullptr);
	g_autofree gchar *contents = g_strdup_printf("#Geeqie collection\n\"%s\"\n", third);
	ASSERT_TRUE(g_file_set_contents(cd->path, contents, -1, nullptr));
	ss->next();
	ASSERT_NE(ss, nullptr);
	EXPECT_EQ(ss->slide_count, 1U);
	EXPECT_STREQ(ss->slide_fd->path, third);
	EXPECT_EQ(collection_list_size(cd), 3U);
	EXPECT_FALSE(cd->changed);
	// An unavailable file retains the last successful snapshot.
	ASSERT_EQ(g_unlink(cd->path), 0);
	ss->next();
	ASSERT_NE(ss, nullptr);
	EXPECT_EQ(ss->slide_count, 1U);
	EXPECT_STREQ(ss->slide_fd->path, third);
}

TEST_F(SlideshowTransitions, CollectionRepeatPreservesUnsavedEdits)
{
	g_autoptr(CollectionData) cd = start_collection_show();
	ASSERT_NE(ss, nullptr);
	ss->next();
	ss->next();
	g_autofree gchar *contents = nullptr;
	gsize length = 0;
	ASSERT_TRUE(g_file_get_contents(cd->path, &contents, &length, nullptr));
	collection_remove(cd, collection_get_first(cd)->fd);
	ASSERT_TRUE(cd->changed);
	ss->next();
	ASSERT_NE(ss, nullptr);
	EXPECT_EQ(ss->slide_count, 2U);
	EXPECT_TRUE(cd->changed);
	g_autofree gchar *after = nullptr;
	ASSERT_TRUE(g_file_get_contents(cd->path, &after, nullptr, nullptr));
	EXPECT_STREQ(contents, after);
}

TEST_F(SlideshowTransitions, CollectionRepeatStopsForEmptySavedCollection)
{
	g_autoptr(CollectionData) cd = start_collection_show();
	ASSERT_NE(ss, nullptr);
	ss->next();
	ss->next();
	ASSERT_TRUE(g_file_set_contents(cd->path, "#Geeqie collection\n", -1, nullptr));
	ss->next();
	EXPECT_EQ(ss, nullptr);
}

TEST_P(SlideshowTransitions, NativeTransitionLoadsAndShowsTheWholeIncomingImage)
{
	const auto type = static_cast<GtkStackTransitionType>(GetParam());
	ASSERT_NO_FATAL_FAILURE(set_color(0xff0000ff));
	g_autoptr(GdkPaintable) outgoing = image_transition_capture(imd);
	ASSERT_NE(outgoing, nullptr);
	g_autoptr(GdkPixbuf) incoming = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, GetParam() % 2 ? 1600 : 2400, GetParam() % 2 ? 2400 : 1600);
	gdk_pixbuf_fill(incoming, 0x0000ffff);
	pr->loading = TRUE;
	pixbuf_renderer_set_pixbuf(pr, incoming, 0.0);
	image_transition_from(imd, outgoing, type, 60);
	EXPECT_TRUE(GTK_IS_STACK(imd->view));
	if (type != GTK_STACK_TRANSITION_TYPE_NONE)
		{
		EXPECT_TRUE(imd->transition_pending);
		ASSERT_TRUE(wait_until([this]()
			{
			return !gtk_widget_get_mapped(imd->pr) &&
			       gtk_widget_get_width(imd->outgoing[imd->outgoing_index]) > 0;
			}));
		EXPECT_EQ(view_pixel(), 0xffff0000U);
		EXPECT_NE(gtk_stack_get_visible_child(GTK_STACK(imd->view)), imd->pr);
		}
	pr->loading = FALSE;
	if (type != GTK_STACK_TRANSITION_TYPE_NONE)
		{
		ASSERT_TRUE(wait_until([this]() { return !imd->transition_pending; }));
		EXPECT_TRUE(image_transition_active(imd));
		}
	ASSERT_TRUE(wait_until([this]() { return !image_transition_active(imd) && ready(); }));
	EXPECT_EQ(gtk_stack_get_visible_child(GTK_STACK(imd->view)), imd->pr);
	EXPECT_EQ(view_pixel(), 0xff0000ffU);
	for (gint y : {pr->y_offset + 2, pr->y_offset + pr->vis_height - 3})
		for (gint x : {pr->x_offset + 2, pr->x_offset + pr->vis_width - 3}) EXPECT_EQ(view_pixel(x, y), 0xff0000ffU);
	EXPECT_EQ(imd->transition_source, 0U);
	EXPECT_EQ(gtk_picture_get_paintable(GTK_PICTURE(imd->outgoing[imd->outgoing_index])), nullptr);
}

INSTANTIATE_TEST_SUITE_P(AllGtkStackTransitions, SlideshowTransitions,
                        ::testing::Range(int(GTK_STACK_TRANSITION_TYPE_NONE),
                                         int(GTK_STACK_TRANSITION_TYPE_ROTATE_LEFT_RIGHT) + 1));

TEST_F(SlideshowTransitions, HistogramWorksWithoutPreloadingOrImageCache)
{
	options->image.image_cache_max = 0;
	ASSERT_NO_FATAL_FAILURE(start_show());
	ss->pause_toggle();
	EXPECT_FALSE(options->image.enable_read_ahead);
	for (int i = 0; i < 2; ++i)
		{
		auto *fd = image_get_fd(imd);
		ASSERT_NE(fd, nullptr);
		EXPECT_EQ(fd->pixbuf, nullptr);
		auto *source = image_get_complete_pixbuf(fd);
		ASSERT_NE(source, nullptr);
		EXPECT_EQ(gdk_pixbuf_get_width(source), gdk_pixbuf_get_width(image_get_pixbuf(imd)));
		EXPECT_EQ(gdk_pixbuf_get_height(source), gdk_pixbuf_get_height(image_get_pixbuf(imd)));
		if (!histmap_get(fd))
			{
			EXPECT_TRUE(histmap_start_idle(fd));
			}
		ASSERT_TRUE(wait_until([fd]() { return histmap_get(fd) != nullptr; }));
		ss->next();
		ASSERT_TRUE(wait_until([this, fd]() { return image_get_fd(imd) != fd && ready(); }));
		}
}

TEST_F(SlideshowTransitions, AutomaticAdvanceAnimatesAndManualAdvanceCancels)
{
	ASSERT_NO_FATAL_FAILURE(start_show());
	ASSERT_TRUE(wait_until([this]() { return image_transition_active(imd); }));
	ASSERT_NE(ss, nullptr);
	EXPECT_EQ(imd->transition_duration, 300U);
	ss->next();
	EXPECT_FALSE(image_transition_active(imd));
	EXPECT_EQ(imd->transition_source, 0U);
	EXPECT_EQ(gtk_stack_get_visible_child(GTK_STACK(imd->view)), imd->pr);
}

TEST_F(SlideshowTransitions, StoppingCancelsPendingTransition)
{
	ASSERT_NO_FATAL_FAILURE(start_show());
	ASSERT_TRUE(wait_until([this]() { return image_transition_active(imd); }));
	delete ss;
	EXPECT_EQ(ss, nullptr);
	EXPECT_FALSE(image_transition_active(imd));
	EXPECT_EQ(imd->transition_source, 0U);
}

TEST_F(SlideshowTransitions, FinalSlideFinishesTransitionAfterShowEnds)
{
	options->slideshow.repeat = FALSE;
	ASSERT_NO_FATAL_FAILURE(start_show());
	ASSERT_TRUE(wait_until([this]() { return ss == nullptr; }));
	ASSERT_TRUE(wait_until([this]() { return !image_transition_active(imd) && ready(); }));
	EXPECT_EQ(gtk_stack_get_visible_child(GTK_STACK(imd->view)), imd->pr);
	EXPECT_EQ(imd->transition_source, 0U);
}

TEST_F(SlideshowTransitions, NoneUsesImmediateChanges)
{
	options->slideshow.transition = GTK_STACK_TRANSITION_TYPE_NONE;
	ASSERT_NO_FATAL_FAILURE(start_show());
	ASSERT_TRUE(wait_until([this]() { return ss->list_done.size() >= 2; }));
	EXPECT_FALSE(image_transition_active(imd));
}

TEST_F(SlideshowTransitions, UnmappingReleasesTransition)
{
	ASSERT_NO_FATAL_FAILURE(set_color(0xff0000ff));
	g_autoptr(GdkPaintable) outgoing = image_transition_capture(imd);
	ASSERT_NE(outgoing, nullptr);
	image_transition_from(imd, outgoing, GTK_STACK_TRANSITION_TYPE_CROSSFADE, 300);
	gtk_widget_set_visible(GTK_WIDGET(window), FALSE);
	EXPECT_FALSE(image_transition_active(imd));
	EXPECT_EQ(imd->transition_source, 0U);
}

TEST_F(SlideshowTransitions, RespectsDisabledDesktopAnimations)
{
	ASSERT_NO_FATAL_FAILURE(set_color(0xff0000ff));
	g_autoptr(GdkPaintable) outgoing = image_transition_capture(imd);
	ASSERT_NE(outgoing, nullptr);
	g_object_set(gtk_settings_get_default(), "gtk-enable-animations", FALSE, nullptr);
	image_transition_from(imd, outgoing, GTK_STACK_TRANSITION_TYPE_CROSSFADE, 300);
	ASSERT_TRUE(wait_until([this]() { return !image_transition_active(imd); }));
	EXPECT_EQ(gtk_stack_get_visible_child(GTK_STACK(imd->view)), imd->pr);
}

TEST_F(SlideshowTransitions, SlowDecodingGetsFullDisplayDelayWithoutTransition)
{
	options->slideshow.transition = GTK_STACK_TRANSITION_TYPE_NONE;
	ASSERT_NO_FATAL_FAILURE(start_show());
	const FileDataRef first(ss->slide_fd);
	pr->loading = TRUE;
	struct DecodeState
	{
		PixbufRenderer *renderer;
		gint64 ready_time;
	} decode{pr, 0};
	const guint source = g_timeout_add(300, +[](gpointer data) -> gboolean
		{
		auto *state = static_cast<DecodeState *>(data);
		state->renderer->loading = FALSE;
		state->ready_time = g_get_monotonic_time();
		return G_SOURCE_REMOVE;
		}, &decode);
	const bool advanced = wait_until([this, &first]() { return ss->slide_fd != first; });
	const gint64 advanced_time = g_get_monotonic_time();
	if (!decode.ready_time) g_source_remove(source);
	EXPECT_TRUE(advanced);
	ASSERT_NE(decode.ready_time, 0);
	EXPECT_GE(advanced_time - decode.ready_time, 90000);
}

TEST_F(SlideshowTransitions, CopyWhileLoadingFinishesInDestination)
{
	ASSERT_NO_FATAL_FAILURE(start_show());
	delete ss;
	g_autofree gchar *path = g_build_filename(directory, "1.png", nullptr);
	const FileDataRef file(file_data_new_group(path));
	file_data_unref(file);
	image_change_fd(imd, file, 0.0);
	ASSERT_NE(imd->il, nullptr);
	auto *copy = image_new(FALSE);
	auto *copy_window = GTK_WINDOW(gtk_window_new());
	gtk_window_set_default_size(copy_window, 120, 100);
	gtk_window_set_child(copy_window, copy->widget);
	gtk_window_present(copy_window);
	image_copy_from_image(copy, imd);
	EXPECT_TRUE(wait_until([copy]()
		{
		auto *renderer = PIXBUF_RENDERER(copy->pr);
		return !copy->il && renderer->pixbuf && !renderer->loading && renderer->complete &&
		       renderer_tiles_is_ready(renderer->renderer);
		}));
	EXPECT_EQ(copy->image_fd, static_cast<FileData *>(file));
	EXPECT_FALSE(copy->unknown);
	gtk_window_destroy(copy_window);
}

TEST_F(SlideshowTransitions, ExternalImageMatchesWholeFullscreenFrameAfterTransition)
{
	const gchar *path = g_getenv("GEEQIE_TEST_SLIDESHOW_IMAGE");
	if (!path) GTEST_SKIP() << "Set GEEQIE_TEST_SLIDESHOW_IMAGE to test a local image such as HEIC";
	ASSERT_NO_FATAL_FAILURE(start_show());
	delete ss;
	gtk_window_present(GTK_WINDOW(layout->window));
	layout_image_full_screen_start(layout);
	ASSERT_TRUE(wait_until([this]() { return gtk_window_is_fullscreen(GTK_WINDOW(layout->full_screen->window)); }, 10000000));
	auto *image = layout->full_screen->imd;
	const FileDataRef sample(file_data_new_group(path));
	file_data_unref(sample);
	auto complete = [image]()
		{
		auto *renderer = PIXBUF_RENDERER(image->pr);
		return !image->il && renderer->pixbuf && !renderer->loading && renderer->complete &&
		       renderer_tiles_is_ready(renderer->renderer) && !image_transition_active(image);
		};
	auto digest = [image]() -> std::string
		{
		auto *snapshot = gtk_snapshot_new();
		GTK_WIDGET_GET_CLASS(image->view)->snapshot(image->view, snapshot);
		g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(snapshot);
		if (!node) return {};
		const gint width = gtk_widget_get_width(image->view);
		const gint height = gtk_widget_get_height(image->view);
		auto *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
		auto *cr = cairo_create(surface);
		gsk_render_node_draw(node, cr);
		cairo_destroy(cr);
		cairo_surface_flush(surface);
		g_autofree gchar *hash = g_compute_checksum_for_data(G_CHECKSUM_SHA256, cairo_image_surface_get_data(surface),
		                                                   cairo_image_surface_get_stride(surface) * height);
		cairo_surface_destroy(surface);
		return hash;
		};
	auto finish_frame = []()
		{
		const gint64 deadline = g_get_monotonic_time() + 50000;
		return wait_until([deadline]() { return g_get_monotonic_time() >= deadline; });
		};
	image_change_fd(image, sample, 0.0);
	ASSERT_TRUE(wait_until(complete, 20000000));
	ASSERT_TRUE(finish_frame());
	ASSERT_FALSE(image->unknown);
	const std::string expected = digest();
	ASSERT_FALSE(expected.empty());
	g_autofree gchar *png = g_build_filename(directory, "0.png", nullptr);
	const FileDataRef previous(file_data_new_group(png));
	file_data_unref(previous);
	image_change_fd(image, previous, 0.0);
	ASSERT_TRUE(wait_until(complete));
	g_autoptr(GdkPaintable) outgoing = image_transition_capture(image);
	ASSERT_NE(outgoing, nullptr);
	image_change_fd(image, sample, 0.0);
	image_transition_from(image, outgoing, GTK_STACK_TRANSITION_TYPE_CROSSFADE, 300);
	ASSERT_TRUE(wait_until(complete, 20000000));
	ASSERT_TRUE(finish_frame());
	EXPECT_EQ(digest(), expected);
	layout_image_full_screen_stop(layout);
}

} // namespace

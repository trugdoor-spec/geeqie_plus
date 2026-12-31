/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "slide-motion.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace
{

/** Part of the movement that takes place at constant speed during the expected display time */
constexpr double STEADY_PART = 0.75;
/** Time constant of the slowdown, relative to the expected display time; continues at the same speed */
constexpr double TAIL_TIME = (1.0 - STEADY_PART) / STEADY_PART;
/** The remaining movement is invisible after this multiple of the expected display time */
constexpr double TAIL_END = 1.0 + (8.0 * TAIL_TIME);

/** Part of a zoom out before it slows down to stop at the whole image */
constexpr double SETTLE_STEADY = 0.6;

/** Time for background work after each frame, in microseconds, unless it finishes earlier */
constexpr gint64 BACKGROUND_TIME = 50000;

/** Distance of the viewer, relative to the larger side of the window */
constexpr double VIEWER_DISTANCE = 2.0;

double viewer_distance(const graphene_size_t &viewport)
{
	return VIEWER_DISTANCE * std::max({viewport.width, viewport.height, 1.0F});
}

double radians(double degrees)
{
	return degrees * G_PI / 180.0;
}

double interpolate(double from, double to, double progress)
{
	return from + ((to - from) * progress);
}

/** Constant speed followed by a constant slowdown to a stop */
double settle_progress(double time)
{
	constexpr double speed = 2.0 / (1.0 + SETTLE_STEADY);
	if (time <= SETTLE_STEADY) return speed * time;
	if (time >= 1.0) return 1.0;
	return 1.0 - (speed * (1.0 - time) * (1.0 - time) / (2.0 * (1.0 - SETTLE_STEADY)));
}

} // namespace

double SlideMotionPose::covering_scale(const graphene_size_t &image, const graphene_size_t &viewport) const
{
	if (image.width <= 0 || image.height <= 0) return 1.0;

	// Directions of the image axes after GTK's rotations about z, y and x.
	struct Axis { double x; double y; double z; };
	const auto rotate = [this](double x, double y) -> Axis
		{
		const double roll_x = (x * std::cos(radians(roll))) - (y * std::sin(radians(roll)));
		const double roll_y = (x * std::sin(radians(roll))) + (y * std::cos(radians(roll)));
		const double yaw_x = roll_x * std::cos(radians(yaw));
		const double yaw_z = -roll_x * std::sin(radians(yaw));
		return {yaw_x,
		        (roll_y * std::cos(radians(pitch))) - (yaw_z * std::sin(radians(pitch))),
		        (roll_y * std::sin(radians(pitch))) + (yaw_z * std::cos(radians(pitch)))};
		};
	const Axis right = rotate(1, 0);
	const Axis down = rotate(0, 1);
	const double distance = viewer_distance(viewport);

	// Find the points of the image plane that appear at the corners to be covered.
	double required = 0;
	for (const double corner_x : {-0.5, 0.5})
		for (const double corner_y : {-0.5, 0.5})
			{
			const double screen_x = (corner_x - x) * image.width;
			const double screen_y = (corner_y - y) * image.height;
			const double a = right.x + (screen_x * right.z / distance);
			const double b = down.x + (screen_x * down.z / distance);
			const double c = right.y + (screen_y * right.z / distance);
			const double d = down.y + (screen_y * down.z / distance);
			const double determinant = (a * d) - (b * c);
			if (std::abs(determinant) < 1e-6) return 1.0;
			const double image_x = ((screen_x * d) - (screen_y * b)) / determinant;
			const double image_y = ((screen_y * a) - (screen_x * c)) / determinant;
			required = std::max({required, std::abs(image_x) * 2 / image.width, std::abs(image_y) * 2 / image.height});
			}
	return required;
}

double SlideMotionPose::containing_factor(const graphene_size_t &image, const graphene_size_t &viewport) const
{
	// An image that was enlarged beyond the view is cropped on purpose.
	if (image.width <= 0 || image.height <= 0 || image.width > viewport.width + 1 || image.height > viewport.height + 1) return 1.0;

	const double distance = viewer_distance(viewport);
	const auto contained = [&](double factor)
		{
		for (const double corner_x : {-0.5, 0.5})
			for (const double corner_y : {-0.5, 0.5})
				{
				const double image_x = corner_x * image.width * scale * factor;
				const double image_y = corner_y * image.height * scale * factor;
				// The same rotations as in covering_scale().
				const double roll_x = (image_x * std::cos(radians(roll))) - (image_y * std::sin(radians(roll)));
				const double roll_y = (image_x * std::sin(radians(roll))) + (image_y * std::cos(radians(roll)));
				const double yaw_x = roll_x * std::cos(radians(yaw));
				const double yaw_z = -roll_x * std::sin(radians(yaw));
				const double pitch_y = (roll_y * std::cos(radians(pitch))) - (yaw_z * std::sin(radians(pitch)));
				const double pitch_z = (roll_y * std::sin(radians(pitch))) + (yaw_z * std::cos(radians(pitch)));
				const double depth = 1.0 - (pitch_z / distance);
				if (depth <= 0 ||
				    std::abs((yaw_x / depth) + (x * image.width)) > (viewport.width / 2.0) + 0.5 ||
				    std::abs((pitch_y / depth) + (y * image.height)) > (viewport.height / 2.0) + 0.5) return false;
				}
		return true;
		};

	if (contained(1.0)) return 1.0;
	double low = 0.1;
	double high = 1.0;
	for (int i = 0; i < 20; ++i)
		{
		const double middle = (low + high) / 2;
		(contained(middle) ? low : high) = middle;
		}
	return low;
}

SlideMotion SlideMotion::create(const SlideMotionSettings &settings, guint32 seed, bool at_rest, gint64 duration, gint64 settle_time)
{
	SlideMotion motion;
	motion.fill = settings.fill;
	motion.at_rest = at_rest;
	motion.seed = seed;
	motion.duration = std::max<gint64>(duration, 1);

	// Always draw the same numbers, whichever effects are enabled.
	g_autoptr(GRand) random = g_rand_new_with_seed(seed);
	const bool zoom_out = g_rand_boolean(random);
	const double pan_x = (g_rand_boolean(random) ? 1 : -1) * g_rand_double_range(random, 0.25, 0.5);
	const double pan_y = (g_rand_boolean(random) ? 1 : -1) * g_rand_double_range(random, 0.25, 0.5);
	const bool glide_vertical = g_rand_boolean(random);
	const double glide_sign = g_rand_boolean(random) ? 1 : -1;
	const double tilt_sign = g_rand_boolean(random) ? 1 : -1;
	const bool tilt_straightens = g_rand_boolean(random);
	const double tilt_3d_direction = g_rand_double_range(random, 0, 2 * G_PI);
	const bool tilt_3d_reversed = g_rand_boolean(random);
	const guint32 mix = g_rand_int(random);

	bool zoom = settings.zoom != SLIDE_MOTION_NONE;
	bool glide = settings.glide;
	bool tilt = settings.tilt;
	bool tilt_3d = settings.tilt_3d;
	if (!settings.combine)
		{
		bool *enabled[4];
		guint count = 0;
		for (bool *effect : {&zoom, &glide, &tilt, &tilt_3d}) if (*effect) enabled[count++] = effect;
		if (count > 0)
			{
			// One of the non-empty combinations of the enabled effects.
			const guint32 selected = 1 + (mix % ((1U << count) - 1));
			for (guint i = 0; i < count; ++i) *enabled[i] = selected & (1U << i);
			}
		}

	const bool out = !at_rest && (settings.zoom == SLIDE_MOTION_ZOOM_OUT || (settings.zoom == SLIDE_MOTION_RANDOM && zoom_out));
	if (zoom)
		{
		const double scale = 1.0 + (std::clamp(settings.zoom_strength, SLIDE_MOTION_STRENGTH_MIN, SLIDE_MOTION_STRENGTH_MAX) / 100.0);
		SlideMotionPose zoomed;
		zoomed.scale = scale;
		if (settings.pan)
			{
			// Scaling about a point beside the center also shifts the image.
			const double strength = std::clamp(settings.pan_strength, SLIDE_MOTION_PAN_MIN, SLIDE_MOTION_PAN_MAX) / 100.0;
			zoomed.x = pan_x * strength * (1.0 - scale);
			zoomed.y = pan_y * strength * (1.0 - scale);
			}
		(out ? motion.from : motion.to) = zoomed;
		}
	if (glide)
		{
		const double distance = glide_sign * std::clamp(settings.glide_strength, SLIDE_MOTION_GLIDE_MIN, SLIDE_MOTION_GLIDE_MAX) / 100.0;
		(glide_vertical ? motion.from.y : motion.from.x) -= distance / 2;
		(glide_vertical ? motion.to.y : motion.to.x) += distance / 2;
		}
	if (tilt)
		{
		const double angle = tilt_sign * std::clamp(settings.tilt_angle, SLIDE_MOTION_TILT_MIN, SLIDE_MOTION_TILT_MAX);
		(tilt_straightens && !at_rest ? motion.from : motion.to).roll = angle;
		}
	if (tilt_3d)
		{
		const double angle = std::clamp(settings.tilt_3d_angle, SLIDE_MOTION_TILT_3D_MIN, SLIDE_MOTION_TILT_3D_MAX);
		SlideMotionPose &far = tilt_3d_reversed && !at_rest ? motion.from : motion.to;
		SlideMotionPose &near = tilt_3d_reversed && !at_rest ? motion.to : motion.from;
		far.pitch = angle * std::sin(tilt_3d_direction);
		far.yaw = angle * std::cos(tilt_3d_direction);
		// Swing through the flat position instead of ending there.
		near.pitch = -far.pitch / 3;
		near.yaw = -far.yaw / 3;
		}
	if (at_rest) motion.from = SlideMotionPose();

	motion.zoom = zoom;
	if (zoom && out) motion.settle_time = settle_time > 0 ? std::min(settle_time, motion.duration) : motion.duration;
	if (zoom && settings.fill)
		{
		// The other effects belong to the enlarged end, so that the whole image
		// is visible at the other one.
		SlideMotionPose &enlarged = out ? motion.from : motion.to;
		SlideMotionPose &whole = out ? motion.to : motion.from;
		if (enlarged.roll == 0.0) enlarged.roll = whole.roll;
		if (std::hypot(whole.pitch, whole.yaw) > std::hypot(enlarged.pitch, enlarged.yaw))
			{
			enlarged.pitch = whole.pitch;
			enlarged.yaw = whole.yaw;
			}
		whole = SlideMotionPose();
		}

	return motion;
}

SlideMotionPose SlideMotion::pose(const graphene_size_t &image, const graphene_size_t &viewport) const
{
	const double time = duration > 0 ? static_cast<double>(elapsed) / duration : TAIL_END;
	const double progress = settle_time > 0 ? settle_progress(static_cast<double>(elapsed) / settle_time)
	                      : time <= 1.0 ? STEADY_PART * time
	                                    : 1.0 - ((1.0 - STEADY_PART) * std::exp(-(time - 1.0) / TAIL_TIME));
	double from_scale = from.scale;
	double to_scale = to.scale;
	if (fill && zoom)
		{
		// Only the enlarged end needs to be larger. The normal position fills the edges.
		from_scale *= from.covering_scale(image, viewport);
		to_scale *= to.covering_scale(image, viewport);
		}
	else if (fill)
		{
		// The same factor for both ends keeps a tilt from looking like a zoom.
		const double from_factor = from.covering_scale(image, viewport) / from.scale;
		const double to_factor = to.covering_scale(image, viewport) / to.scale;
		const double factor = std::max({1.0, from_factor, to_factor});
		if (!at_rest) from_scale *= factor;
		to_scale *= factor;
		}
	else if (zoom)
		{
		// All corners are visible where the image is smallest.
		const bool out = from.scale > to.scale;
		(out ? to_scale : from_scale) *= (out ? to : from).containing_factor(image, viewport);
		}
	else
		{
		const double to_factor = to.containing_factor(image, viewport);
		const double factor = std::min(from.containing_factor(image, viewport), to_factor);
		if (!at_rest) from_scale *= factor;
		to_scale *= factor;
		}

	SlideMotionPose current;
	current.x = interpolate(from.x, to.x, progress);
	current.y = interpolate(from.y, to.y, progress);
	current.roll = interpolate(from.roll, to.roll, progress);
	current.pitch = interpolate(from.pitch, to.pitch, progress);
	current.yaw = interpolate(from.yaw, to.yaw, progress);
	current.scale = interpolate(from_scale, to_scale, progress);
	if (fill) current.scale = std::max(current.scale, current.covering_scale(image, viewport));
	return current;
}

bool SlideMotion::finished() const
{
	return settle_time > 0 ? elapsed >= settle_time : elapsed >= duration * TAIL_END;
}

void SlideMotion::advance(gint64 frame_time)
{
	if (last_frame > 0 && !paused && !finished()) elapsed += std::max<gint64>(frame_time - last_frame, 0);
	last_frame = frame_time;
}

void SlideMotion::save_and_apply(GtkSnapshot *snapshot, const graphene_rect_t &image, const graphene_size_t &viewport) const
{
	const SlideMotionPose current = pose(image.size, viewport);
	const float center_x = image.origin.x + (image.size.width / 2);
	const float center_y = image.origin.y + (image.size.height / 2);
	const graphene_point_t center{static_cast<float>(center_x + (current.x * image.size.width)),
	                              static_cast<float>(center_y + (current.y * image.size.height))};
	const graphene_point_t origin{-center_x, -center_y};

	gtk_snapshot_save(snapshot);
	gtk_snapshot_translate(snapshot, &center);
	if (current.pitch != 0.0 || current.yaw != 0.0)
		{
		gtk_snapshot_perspective(snapshot, static_cast<float>(viewer_distance(viewport)));
		gtk_snapshot_rotate_3d(snapshot, static_cast<float>(current.pitch), graphene_vec3_x_axis());
		gtk_snapshot_rotate_3d(snapshot, static_cast<float>(current.yaw), graphene_vec3_y_axis());
		}
	if (current.roll != 0.0) gtk_snapshot_rotate(snapshot, static_cast<float>(current.roll));
	gtk_snapshot_scale(snapshot, static_cast<float>(current.scale), static_cast<float>(current.scale));
	gtk_snapshot_translate(snapshot, &origin);
}

SlideMotionPacer::~SlideMotionPacer()
{
	g_clear_handle_id(&idle_id, g_source_remove);
}

bool SlideMotionPacer::may_draw() const
{
	return !idle_id || (painted > 0 && g_get_monotonic_time() - painted >= BACKGROUND_TIME);
}

void SlideMotionPacer::frame_queued()
{
	g_clear_handle_id(&idle_id, g_source_remove);
	painted = 0;

	// The first source runs directly after painting, the second one after all other work.
	idle_id = g_idle_add_full(GDK_PRIORITY_REDRAW + 1, [](gpointer data) -> gboolean
		{
		auto *pacer = static_cast<SlideMotionPacer *>(data);
		pacer->painted = g_get_monotonic_time();
		pacer->idle_id = g_idle_add_full(G_PRIORITY_LOW + 1, [](gpointer data) -> gboolean
			{
			static_cast<SlideMotionPacer *>(data)->idle_id = 0;
			return G_SOURCE_REMOVE;
			}, pacer, nullptr);
		return G_SOURCE_REMOVE;
		}, this, nullptr);
}

/*
 *-----------------------------------------------------------------------------
 * outgoing slide
 *-----------------------------------------------------------------------------
 */

struct SlideMotionPaintable
{
	GObject parent;

	GskRenderNode *background;
	GskRenderNode *image;
	GskRenderNode *overlay;
	graphene_rect_t bounds;
	SlideMotion motion;
	SlideMotionPacer *pacer;
	gint width;
	gint height;
};

struct SlideMotionPaintableClass
{
	GObjectClass parent_class;
};

static void slide_motion_paintable_iface_init(GdkPaintableInterface *iface);
static GType slide_motion_paintable_get_type();

G_DEFINE_TYPE_WITH_CODE(SlideMotionPaintable, slide_motion_paintable, G_TYPE_OBJECT,
                        G_IMPLEMENT_INTERFACE(GDK_TYPE_PAINTABLE, slide_motion_paintable_iface_init))

static SlideMotionPaintable *slide_motion_paintable_cast(gpointer object)
{
	return G_TYPE_CHECK_INSTANCE_CAST(object, slide_motion_paintable_get_type(), SlideMotionPaintable);
}

static void slide_motion_paintable_finalize(GObject *object)
{
	auto *self = slide_motion_paintable_cast(object);
	g_clear_pointer(&self->background, gsk_render_node_unref);
	g_clear_pointer(&self->image, gsk_render_node_unref);
	g_clear_pointer(&self->overlay, gsk_render_node_unref);
	delete self->pacer;
	G_OBJECT_CLASS(slide_motion_paintable_parent_class)->finalize(object);
}

static void slide_motion_paintable_class_init(SlideMotionPaintableClass *klass)
{
	G_OBJECT_CLASS(klass)->finalize = slide_motion_paintable_finalize;
}

static void slide_motion_paintable_init(SlideMotionPaintable *self)
{
	self->motion = SlideMotion();
	self->pacer = new SlideMotionPacer();
}

/** Fill the parts of @p area that are outside of @p image. */
static void slide_motion_snapshot_borders(GtkSnapshot *snapshot, const GdkRGBA &color, const graphene_rect_t &area, const graphene_rect_t &image)
{
	const float area_right = area.origin.x + area.size.width;
	const float area_bottom = area.origin.y + area.size.height;
	const float left = std::clamp(image.origin.x, area.origin.x, area_right);
	const float right = std::clamp(image.origin.x + image.size.width, left, area_right);
	const float top = std::clamp(image.origin.y, area.origin.y, area_bottom);
	const float bottom = std::clamp(image.origin.y + image.size.height, top, area_bottom);
	const auto append = [snapshot, &color](float x1, float y1, float x2, float y2)
		{
		if (x2 <= x1 || y2 <= y1) return;
		graphene_rect_t border;
		graphene_rect_init(&border, x1, y1, x2 - x1, y2 - y1);
		gtk_snapshot_append_color(snapshot, &color, &border);
		};

	append(area.origin.x, area.origin.y, area_right, top);
	append(area.origin.x, bottom, area_right, area_bottom);
	append(area.origin.x, top, left, bottom);
	append(right, top, area_right, bottom);
}

static void slide_motion_paintable_draw(SlideMotionPaintable *self, GtkSnapshot *snapshot, double width, double height, double opacity)
{
	graphene_rect_t viewport;
	graphene_rect_init(&viewport, 0, 0, self->width, self->height);

	gtk_snapshot_save(snapshot);
	gtk_snapshot_scale(snapshot, static_cast<float>(width / self->width), static_cast<float>(height / self->height));
	gtk_snapshot_push_clip(snapshot, &viewport);

	/* The layers can only be made translucent one by one if they do not
	 * overlap. This avoids an offscreen image, except for blurred backgrounds. */
	const bool translucent = opacity < 1.0;
	const bool separate = translucent && self->image && self->background &&
	                      gsk_render_node_get_node_type(self->background) == GSK_COLOR_NODE;
	if (translucent && !separate) gtk_snapshot_push_opacity(snapshot, opacity);
	const SlideMotionPose pose = self->motion.pose(self->bounds.size, viewport.size);
	if (separate)
		{
		GdkRGBA color = *gsk_color_node_get_color(self->background);
		color.alpha *= opacity;
		if (pose.rotated())
			{
			// Extend the plane of the image beyond the window on all sides.
			const auto margin = static_cast<float>(1.5 * std::max(viewport.size.width, viewport.size.height) / pose.scale);
			graphene_rect_t plane = self->bounds;
			graphene_rect_inset(&plane, -margin, -margin);
			self->motion.save_and_apply(snapshot, self->bounds, viewport.size);
			slide_motion_snapshot_borders(snapshot, color, plane, self->bounds);
			gtk_snapshot_restore(snapshot);
			}
		else
			{
			graphene_rect_t image;
			graphene_rect_init(&image,
			                   self->bounds.origin.x + (self->bounds.size.width * (0.5 + pose.x - (pose.scale / 2))),
			                   self->bounds.origin.y + (self->bounds.size.height * (0.5 + pose.y - (pose.scale / 2))),
			                   self->bounds.size.width * pose.scale, self->bounds.size.height * pose.scale);
			slide_motion_snapshot_borders(snapshot, color, viewport, image);
			}
		}
	else if (self->background)
		{
		gtk_snapshot_append_node(snapshot, self->background);
		}
	if (self->image)
		{
		self->motion.save_and_apply(snapshot, self->bounds, viewport.size);
		if (separate) gtk_snapshot_push_opacity(snapshot, opacity);
		gtk_snapshot_append_node(snapshot, self->image);
		if (separate) gtk_snapshot_pop(snapshot);
		gtk_snapshot_restore(snapshot);
		}
	if (self->overlay)
		{
		if (separate) gtk_snapshot_push_opacity(snapshot, opacity);
		gtk_snapshot_append_node(snapshot, self->overlay);
		if (separate) gtk_snapshot_pop(snapshot);
		}
	if (translucent && !separate) gtk_snapshot_pop(snapshot);

	gtk_snapshot_pop(snapshot);
	gtk_snapshot_restore(snapshot);
}

static void slide_motion_paintable_snapshot(GdkPaintable *paintable, GdkSnapshot *snapshot, double width, double height)
{
	slide_motion_paintable_draw(slide_motion_paintable_cast(paintable), GTK_SNAPSHOT(snapshot), width, height, 1.0);
}

static void slide_motion_paintable_iface_init(GdkPaintableInterface *iface)
{
	iface->snapshot = slide_motion_paintable_snapshot;
	iface->get_flags = [](GdkPaintable *) { return GDK_PAINTABLE_STATIC_SIZE; };
	iface->get_intrinsic_width = [](GdkPaintable *paintable) { return slide_motion_paintable_cast(paintable)->width; };
	iface->get_intrinsic_height = [](GdkPaintable *paintable) { return slide_motion_paintable_cast(paintable)->height; };
}

GdkPaintable *slide_motion_paintable_new(GskRenderNode *background, GskRenderNode *image, GskRenderNode *overlay,
                                         const graphene_rect_t &bounds, const SlideMotion &motion,
                                         gint width, gint height)
{
	auto *self = slide_motion_paintable_cast(g_object_new(slide_motion_paintable_get_type(), nullptr));
	self->background = background;
	self->image = image;
	self->overlay = overlay;
	self->bounds = bounds;
	self->motion = motion;
	self->width = std::max(width, 1);
	self->height = std::max(height, 1);
	return GDK_PAINTABLE(self);
}

bool slide_motion_is_paintable(gpointer paintable)
{
	return paintable && G_TYPE_CHECK_INSTANCE_TYPE(paintable, slide_motion_paintable_get_type());
}

void slide_motion_paintable_advance(GdkPaintable *paintable, gint64 frame_time)
{
	slide_motion_paintable_cast(paintable)->motion.advance(frame_time);
}

void slide_motion_paintable_snapshot_fade(GdkPaintable *paintable, GtkSnapshot *snapshot, double width, double height, double opacity)
{
	slide_motion_paintable_draw(slide_motion_paintable_cast(paintable), snapshot, width, height, opacity);
}

static gboolean slide_motion_picture_tick_cb(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
	auto *paintable = gtk_picture_get_paintable(GTK_PICTURE(widget));
	if (paintable != data || !slide_motion_is_paintable(paintable)) return G_SOURCE_REMOVE;

	auto *self = slide_motion_paintable_cast(paintable);
	self->motion.advance(gdk_frame_clock_get_frame_time(clock));
	if (self->pacer->may_draw())
		{
		gdk_paintable_invalidate_contents(paintable);
		self->pacer->frame_queued();
		}
	return self->motion.finished() ? G_SOURCE_REMOVE : G_SOURCE_CONTINUE;
}

void slide_motion_picture_animate(GtkPicture *picture)
{
	auto *paintable = gtk_picture_get_paintable(picture);
	if (!slide_motion_is_paintable(paintable) || slide_motion_paintable_cast(paintable)->motion.finished()) return;

	// Only compared, so that a hidden picture does not retain the image.
	gtk_widget_add_tick_callback(GTK_WIDGET(picture), slide_motion_picture_tick_cb, paintable, nullptr);
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */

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

/** Time for background work after each frame, in microseconds, unless it finishes earlier */
constexpr gint64 BACKGROUND_TIME = 50000;

} // namespace

SlideMotion SlideMotion::create(SlideMotionMode mode, gint strength, bool pan, gint64 duration)
{
	SlideMotion motion;
	motion.duration = std::max<gint64>(duration, 1);
	motion.scale_to = 1.0 + (std::clamp(strength, SLIDE_MOTION_STRENGTH_MIN, SLIDE_MOTION_STRENGTH_MAX) / 100.0);

	if (mode == SLIDE_MOTION_ZOOM_OUT || (mode == SLIDE_MOTION_RANDOM && g_random_boolean()))
		{
		std::swap(motion.scale_from, motion.scale_to);
		}

	if (pan)
		{
		// Stay away from the center, where the drift would not be noticeable.
		motion.anchor_x = g_random_boolean() ? g_random_double_range(0.0, 0.25) : g_random_double_range(0.75, 1.0);
		motion.anchor_y = g_random_boolean() ? g_random_double_range(0.0, 0.25) : g_random_double_range(0.75, 1.0);
		}

	return motion;
}

double SlideMotion::scale() const
{
	const double time = duration > 0 ? static_cast<double>(elapsed) / duration : TAIL_END;
	const double progress = time <= 1.0 ? STEADY_PART * time
	                                    : 1.0 - ((1.0 - STEADY_PART) * std::exp(-(time - 1.0) / TAIL_TIME));
	return scale_from + ((scale_to - scale_from) * progress);
}

bool SlideMotion::finished() const
{
	return elapsed >= duration * TAIL_END;
}

void SlideMotion::advance(gint64 frame_time)
{
	if (last_frame > 0 && !paused && !finished()) elapsed += std::max<gint64>(frame_time - last_frame, 0);
	last_frame = frame_time;
}

void SlideMotion::save_and_apply(GtkSnapshot *snapshot, const graphene_rect_t &image) const
{
	const auto x = static_cast<float>(image.origin.x + (image.size.width * anchor_x));
	const auto y = static_cast<float>(image.origin.y + (image.size.height * anchor_y));
	const auto factor = static_cast<float>(scale());
	const graphene_point_t anchor{x, y};
	const graphene_point_t origin{-x, -y};

	gtk_snapshot_save(snapshot);
	gtk_snapshot_translate(snapshot, &anchor);
	gtk_snapshot_scale(snapshot, factor, factor);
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

static void slide_motion_paintable_snapshot(GdkPaintable *paintable, GdkSnapshot *gdk_snapshot, double width, double height)
{
	auto *self = slide_motion_paintable_cast(paintable);
	auto *snapshot = GTK_SNAPSHOT(gdk_snapshot);
	graphene_rect_t viewport;
	graphene_rect_init(&viewport, 0, 0, self->width, self->height);

	gtk_snapshot_save(snapshot);
	gtk_snapshot_scale(snapshot, static_cast<float>(width / self->width), static_cast<float>(height / self->height));
	gtk_snapshot_push_clip(snapshot, &viewport);
	if (self->background) gtk_snapshot_append_node(snapshot, self->background);
	if (self->image)
		{
		self->motion.save_and_apply(snapshot, self->bounds);
		gtk_snapshot_append_node(snapshot, self->image);
		gtk_snapshot_restore(snapshot);
		}
	if (self->overlay) gtk_snapshot_append_node(snapshot, self->overlay);
	gtk_snapshot_pop(snapshot);
	gtk_snapshot_restore(snapshot);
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

static gboolean slide_motion_picture_tick_cb(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
	auto *paintable = gtk_picture_get_paintable(GTK_PICTURE(widget));
	if (paintable != data) return G_SOURCE_REMOVE;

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
	if (!paintable || !G_TYPE_CHECK_INSTANCE_TYPE(paintable, slide_motion_paintable_get_type())) return;

	gtk_widget_add_tick_callback(GTK_WIDGET(picture), slide_motion_picture_tick_cb, g_object_ref(paintable), g_object_unref);
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */

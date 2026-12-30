/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file
 * @brief Slow zoom and pan of the displayed image during a slideshow
 */

#ifndef SLIDE_MOTION_H
#define SLIDE_MOTION_H

#include <gtk/gtk.h>

enum SlideMotionMode : gint {
	SLIDE_MOTION_NONE = 0,
	SLIDE_MOTION_ZOOM_IN,
	SLIDE_MOTION_ZOOM_OUT,
	SLIDE_MOTION_RANDOM
};

constexpr gint SLIDE_MOTION_STRENGTH_MIN = 3;
constexpr gint SLIDE_MOTION_STRENGTH_MAX = 20;

/**
 * @brief Zoom of one slide about a fixed point of the image
 *
 * The scale never falls below 1, so no additional background is uncovered.
 * An off-center anchor makes the image drift while it is scaled.
 * The speed is constant for the expected duration. If the next image takes
 * longer to load, the movement slows down gradually instead of stopping.
 */
struct SlideMotion
{
	double scale_from = 1.0;
	double scale_to = 1.0;
	double anchor_x = 0.5; /**< fraction of the image width */
	double anchor_y = 0.5; /**< fraction of the image height */
	gint64 duration = 0; /**< expected display time in microseconds */
	gint64 elapsed = 0; /**< microseconds */
	gint64 last_frame = 0; /**< frame clock time of the last advance() */
	bool paused = false;

	/** @param strength Largest additional size in percent */
	static SlideMotion create(SlideMotionMode mode, gint strength, bool pan, gint64 duration);

	[[nodiscard]] double scale() const;
	[[nodiscard]] bool finished() const;
	void advance(gint64 frame_time);
	/** Transform everything appended to @p snapshot until the matching gtk_snapshot_restore(). */
	void save_and_apply(GtkSnapshot *snapshot, const graphene_rect_t &image) const;
};

/**
 * @brief Leaves time for background work between the frames of an animation
 *
 * Images are loaded and rendered by idle sources, which have a lower priority
 * than drawing. If drawing takes as long as a frame lasts, an animation would
 * prevent the next slide from ever becoming ready.
 */
class SlideMotionPacer
{
public:
	SlideMotionPacer() = default;
	~SlideMotionPacer();
	SlideMotionPacer(const SlideMotionPacer &) = delete;
	SlideMotionPacer &operator=(const SlideMotionPacer &) = delete;

	/** Background work was finished, or has had its share of time, since the last frame */
	[[nodiscard]] bool may_draw() const;
	/** Call when a frame is queued. */
	void frame_queued();

private:
	guint idle_id = 0;
	gint64 painted = 0; /**< monotonic time, 0 until the queued frame was painted */
};

/**
 * @brief Paintable that continues the motion of a slide after its image was replaced
 * @param background,image,overlay Layers from back to front; owned, each may be nullptr
 * @param bounds Untransformed position of the image
 * @return Owned reference
 */
GdkPaintable *slide_motion_paintable_new(GskRenderNode *background, GskRenderNode *image, GskRenderNode *overlay,
                                         const graphene_rect_t &bounds, const SlideMotion &motion,
                                         gint width, gint height);

/** @brief Animate the paintable of a picture, if it was created by slide_motion_paintable_new() */
void slide_motion_picture_animate(GtkPicture *picture);

#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */

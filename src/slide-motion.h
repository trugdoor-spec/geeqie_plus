/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file
 * @brief Slow movement of the displayed image during a slideshow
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

/** Limits of the effect strengths, shared by the configuration file and the effects window */
constexpr gint SLIDE_MOTION_STRENGTH_MIN = 3; /**< percent */
constexpr gint SLIDE_MOTION_STRENGTH_MAX = 20;
constexpr gint SLIDE_MOTION_PAN_MIN = 10; /**< percent of the distance to the edge */
constexpr gint SLIDE_MOTION_PAN_MAX = 100;
constexpr gint SLIDE_MOTION_GLIDE_MIN = 2; /**< percent of the image size */
constexpr gint SLIDE_MOTION_GLIDE_MAX = 15;
constexpr gint SLIDE_MOTION_TILT_MIN = 1; /**< degrees */
constexpr gint SLIDE_MOTION_TILT_MAX = 10;
constexpr gint SLIDE_MOTION_TILT_3D_MIN = 1; /**< degrees */
constexpr gint SLIDE_MOTION_TILT_3D_MAX = 20;
/** Size of whole images in a slideshow, percent of the view */
constexpr gint SLIDESHOW_FIT_MIN = 50;
constexpr gint SLIDESHOW_FIT_MAX = 100;

struct SlideMotionSettings
{
	SlideMotionMode zoom = SLIDE_MOTION_NONE;
	gint zoom_strength = 8;
	bool pan = true; /**< zoom towards a point beside the center */
	gint pan_strength = 100;
	bool glide = false;
	gint glide_strength = 5;
	bool tilt = false;
	gint tilt_angle = 2;
	bool tilt_3d = false;
	gint tilt_3d_angle = 6;
	bool fill = true; /**< enlarge the image so that no additional background is uncovered; otherwise keep all corners visible */
	bool combine = false; /**< use all enabled effects for every image instead of a random mix */

	[[nodiscard]] bool active() const { return zoom != SLIDE_MOTION_NONE || glide || tilt || tilt_3d; }
};

/** Position of the image relative to its normal one; the default leaves it unchanged */
struct SlideMotionPose
{
	double scale = 1.0;
	double x = 0.0; /**< fraction of the image width */
	double y = 0.0; /**< fraction of the image height */
	double roll = 0.0; /**< degrees, in the plane of the screen */
	double pitch = 0.0; /**< degrees, about the horizontal axis */
	double yaw = 0.0; /**< degrees, about the vertical axis */

	[[nodiscard]] bool rotated() const { return roll != 0.0 || pitch != 0.0 || yaw != 0.0; }
	/** Smallest scale with which the image covers its normal position */
	[[nodiscard]] double covering_scale(const graphene_size_t &image, const graphene_size_t &viewport) const;
	/** Factor of at most 1 that brings all corners of a centered image into the viewport */
	[[nodiscard]] double containing_factor(const graphene_size_t &image, const graphene_size_t &viewport) const;
};

/**
 * @brief Movement of one slide
 *
 * The speed is constant for the expected duration. If the next image takes
 * longer to load, the movement slows down gradually instead of stopping.
 * A zoom out ends earlier, so that the whole image is seen before the next one.
 */
struct SlideMotion
{
	SlideMotionPose from;
	SlideMotionPose to;
	bool fill = true;
	bool at_rest = false; /**< starts at the normal position of an image that is already displayed */
	guint32 seed = 0;
	bool zoom = false; /**< the end with the smaller scale shows the whole image */
	gint64 duration = 0; /**< expected display time in microseconds */
	gint64 settle_time = 0; /**< when a zoom out has reached the normal position, or 0 for other movements */
	gint64 elapsed = 0; /**< microseconds */
	gint64 last_frame = 0; /**< frame clock time of the last advance() */
	bool paused = false;

	/**
	 * @param seed Selects the effects and directions, so that changed settings
	 * can be applied to a slide without choosing different directions
	 * @param settle_time When a zoom out has to be complete; 0 is the end of the duration
	 */
	static SlideMotion create(const SlideMotionSettings &settings, guint32 seed, bool at_rest, gint64 duration, gint64 settle_time = 0);

	/** Current pose, including the scale that is required to fill the edges */
	[[nodiscard]] SlideMotionPose pose(const graphene_size_t &image, const graphene_size_t &viewport) const;
	[[nodiscard]] bool finished() const;
	void advance(gint64 frame_time);
	/** Transform everything appended to @p snapshot until the matching gtk_snapshot_restore(). */
	void save_and_apply(GtkSnapshot *snapshot, const graphene_rect_t &image, const graphene_size_t &viewport) const;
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

/** @brief Whether the paintable was created by slide_motion_paintable_new() */
bool slide_motion_is_paintable(gpointer paintable);

void slide_motion_paintable_advance(GdkPaintable *paintable, gint64 frame_time);

/**
 * @brief Draw the paintable translucently over the image that replaces it
 *
 * The result equals a cross-fade. GtkStack renders both of its children into
 * temporary images of the full window size for every frame, which is too slow
 * for large displays. This draws the existing textures directly.
 */
void slide_motion_paintable_snapshot_fade(GdkPaintable *paintable, GtkSnapshot *snapshot, double width, double height, double opacity);

/** @brief Animate the paintable of a picture, if it was created by slide_motion_paintable_new() */
void slide_motion_picture_animate(GtkPicture *picture);

#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */

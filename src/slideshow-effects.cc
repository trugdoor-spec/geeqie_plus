/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "slideshow-effects.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <type_traits>
#include <utility>
#include <vector>

#include <gtk/gtk.h>

#include "fullscreen.h"
#include "intl.h"
#include "layout-image.h"
#include "layout.h"
#include "options.h"
#include "slide-motion.h"
#include "slideshow.h"

namespace
{

constexpr gint SPACING = 6;
constexpr gint BORDER = 12;

struct EffectsWindow
{
	GtkWidget *window = nullptr;
	LayoutWindow *lw = nullptr;
	GtkWidget *zoom_direction = nullptr;
	GtkWidget *notice = nullptr;
	std::vector<std::function<void()>> refresh; /**< copy the options to the widgets */
	bool refreshing = false;
	decltype(ConfOptions::slideshow) applied{}; /**< options when the slide was last updated */

	void show_options()
	{
		refreshing = true;
		for (const auto &update : refresh) update();
		refreshing = false;
	}

	/** The user operated a control. */
	void changed()
	{
		show_options();

		// Timing and transitions apply to the next slide.
		applied.delay = options->slideshow.delay;
		applied.transition = options->slideshow.transition;
		applied.transition_duration = options->slideshow.transition_duration;
		static_assert(std::has_unique_object_representations_v<decltype(applied)>);
		if (memcmp(&applied, &options->slideshow, sizeof(applied)) == 0) return;

		applied = options->slideshow;
		if (layout_valid(&lw) && lw->slideshow) lw->slideshow->update_motion();
	}
};

EffectsWindow *effects = nullptr;

/** Sliders must not change when the pointer passes over them while scrolling. */
void ignore_scrolling(GtkWidget *widget)
{
	auto *controller = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
	gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_CAPTURE);
	g_signal_connect(controller, "scroll", G_CALLBACK(+[](GtkEventControllerScroll *, gdouble, gdouble, gpointer) -> gboolean { return TRUE; }), nullptr);
	gtk_widget_add_controller(widget, controller);
}

template<typename Function>
void connect(EffectsWindow *ew, GtkWidget *widget, const char *signal, Function function)
{
	struct Handler { EffectsWindow *ew; Function function; };
	auto *handler = new Handler{ew, function};
	auto *closure = g_cclosure_new_swap(G_CALLBACK(+[](Handler *data)
		{
		if (data->ew->refreshing) return;
		data->function();
		data->ew->changed();
		}), handler, [](gpointer data, GClosure *) { delete static_cast<Handler *>(data); });
	g_signal_connect_closure(widget, signal, closure, FALSE);
}

GtkWidget *check_new(EffectsWindow *ew, const char *text, const char *tooltip, gboolean *option)
{
	auto *check = gtk_check_button_new_with_mnemonic(text);
	gtk_widget_set_tooltip_text(check, tooltip);
	ew->refresh.emplace_back([check, option]() { gtk_check_button_set_active(GTK_CHECK_BUTTON(check), *option); });
	connect(ew, check, "toggled", [check, option]() { *option = gtk_check_button_get_active(GTK_CHECK_BUTTON(check)); });
	return check;
}

/**
 * @param format printf format of the value, with one double
 * @param divisor Converts the option to the displayed value
 */
GtkWidget *scale_new(EffectsWindow *ew, const char *label, const char *format, gint minimum, gint maximum, gint step, double divisor,
                     gint *option, const std::function<bool()> &enabled)
{
	struct Format { const char *text; double divisor; };
	auto *scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, minimum, maximum, step);
	gtk_accessible_update_property(GTK_ACCESSIBLE(scale), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
	gtk_widget_set_size_request(scale, 220, -1);
	gtk_widget_set_hexpand(scale, TRUE);
	gtk_scale_set_draw_value(GTK_SCALE(scale), TRUE);
	gtk_scale_set_value_pos(GTK_SCALE(scale), GTK_POS_RIGHT);
	gtk_scale_set_format_value_func(GTK_SCALE(scale), [](GtkScale *, double value, gpointer data) -> char *
		{
		const auto *format = static_cast<Format *>(data);
_Pragma("GCC diagnostic push")
_Pragma("GCC diagnostic ignored \"-Wformat-nonliteral\"")
		return g_strdup_printf(format->text, value / format->divisor);
_Pragma("GCC diagnostic pop")
		}, new Format{format, divisor}, [](gpointer data) { delete static_cast<Format *>(data); });
	ignore_scrolling(scale);
	ew->refresh.emplace_back([scale, option, enabled]()
		{
		gtk_range_set_value(GTK_RANGE(scale), *option);
		gtk_widget_set_sensitive(scale, enabled());
		});
	connect(ew, scale, "value-changed", [scale, option, step]()
		{
		*option = static_cast<gint>((gtk_range_get_value(GTK_RANGE(scale)) / step) + 0.5) * step;
		});
	return scale;
}

GtkWidget *heading_new(const char *text)
{
	auto *label = gtk_label_new(text);
	gtk_widget_add_css_class(label, "heading");
	gtk_widget_set_halign(label, GTK_ALIGN_START);
	gtk_widget_set_margin_top(label, SPACING);
	return label;
}

GtkWidget *button_new(EffectsWindow *ew, GtkWidget *box, const char *text, const char *tooltip, void (*function)(EffectsWindow *))
{
	auto *button = gtk_button_new_with_mnemonic(text);
	gtk_widget_set_tooltip_text(button, tooltip);
	gtk_widget_set_hexpand(button, TRUE);
	gtk_box_append(GTK_BOX(box), button);
	connect(ew, button, "clicked", [ew, function]() { function(ew); });
	return button;
}

void motion_off()
{
	options->slideshow.motion = SLIDE_MOTION_NONE;
	options->slideshow.motion_glide = FALSE;
	options->slideshow.motion_tilt = FALSE;
	options->slideshow.motion_tilt_3d = FALSE;
}

void preset_subtle(EffectsWindow *)
{
	motion_off();
	options->slideshow.motion = SLIDE_MOTION_RANDOM;
	options->slideshow.motion_strength = 8;
	options->slideshow.motion_pan = TRUE;
	options->slideshow.motion_pan_strength = 100;
	options->slideshow.motion_tilt = TRUE;
	options->slideshow.motion_tilt_angle = 1;
	options->slideshow.motion_fill = TRUE;
	options->slideshow.motion_combine = FALSE;
}

void preset_lively(EffectsWindow *)
{
	options->slideshow.motion = SLIDE_MOTION_RANDOM;
	options->slideshow.motion_strength = 15;
	options->slideshow.motion_pan = TRUE;
	options->slideshow.motion_pan_strength = 100;
	options->slideshow.motion_glide = TRUE;
	options->slideshow.motion_glide_strength = 6;
	options->slideshow.motion_tilt = TRUE;
	options->slideshow.motion_tilt_angle = 3;
	options->slideshow.motion_tilt_3d = TRUE;
	options->slideshow.motion_tilt_3d_angle = 8;
	options->slideshow.motion_fill = TRUE;
	options->slideshow.motion_combine = FALSE;
}

void reset(EffectsWindow *)
{
	static const ConfOptions *defaults = conf_options_new();
	const auto random = options->slideshow.random;
	const auto repeat = options->slideshow.repeat;
	const auto blurred_background = options->slideshow.blurred_background;
	const auto delay_step = options->slideshow.delay_step;
	options->slideshow = defaults->slideshow;
	options->slideshow.random = random;
	options->slideshow.repeat = repeat;
	options->slideshow.blurred_background = blurred_background;
	options->slideshow.delay_step = delay_step;
}

void next_photo(EffectsWindow *ew)
{
	if (!layout_valid(&ew->lw)) return;
	if (ew->lw->slideshow)
		{
		ew->lw->slideshow->advance();
		}
	else
		{
		layout_image_slideshow_start(ew->lw);
		}
}

void show_notice(EffectsWindow *ew)
{
	gboolean animations = TRUE;
	g_object_get(gtk_widget_get_settings(ew->window), "gtk-enable-animations", &animations, nullptr);
	gtk_widget_set_visible(ew->notice, !animations);
}

GtkWidget *effects_new(EffectsWindow *ew)
{
	auto &slideshow = options->slideshow;
	auto *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, SPACING);
	gtk_widget_set_margin_start(box, BORDER);
	gtk_widget_set_margin_end(box, BORDER);
	gtk_widget_set_margin_top(box, BORDER);
	gtk_widget_set_margin_bottom(box, BORDER);

	ew->notice = gtk_label_new(_("Animations are turned off by the system, so movement and transitions are not shown. This can also be caused by a remote desktop connection."));
	gtk_label_set_wrap(GTK_LABEL(ew->notice), TRUE);
	gtk_label_set_max_width_chars(GTK_LABEL(ew->notice), 45);
	gtk_label_set_xalign(GTK_LABEL(ew->notice), 0);
	gtk_widget_add_css_class(ew->notice, "warning");
	gtk_box_append(GTK_BOX(box), ew->notice);

	auto *presets = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING);
	gtk_box_append(GTK_BOX(box), presets);
	button_new(ew, presets, _("S_ubtle"), _("Gentle zoom with a slight tilt"), preset_subtle);
	button_new(ew, presets, _("_Lively"), _("Random mix of all effects"), preset_lively);
	button_new(ew, presets, _("_Off"), _("No movement; keeps the strengths"), [](EffectsWindow *) { motion_off(); });

	gtk_box_append(GTK_BOX(box), heading_new(_("Movement")));
	auto *grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(grid), SPACING);
	gtk_grid_set_column_spacing(GTK_GRID(grid), BORDER);
	gtk_box_append(GTK_BOX(box), grid);
	gint row = 0;
	const auto add_row = [grid, &row](GtkWidget *label, GtkWidget *control)
		{
		gtk_widget_set_halign(label, GTK_ALIGN_START);
		gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
		gtk_grid_attach(GTK_GRID(grid), control, 1, row, 1, 1);
		++row;
		};

	const char *directions[] = { _("In"), _("Out"), _("In or out"), nullptr };
	static_assert(G_N_ELEMENTS(directions) == SLIDE_MOTION_RANDOM + 1);
	ew->zoom_direction = gtk_drop_down_new_from_strings(directions);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(ew->zoom_direction), SLIDE_MOTION_RANDOM - 1);
	gtk_widget_set_halign(ew->zoom_direction, GTK_ALIGN_START);
	gtk_accessible_update_property(GTK_ACCESSIBLE(ew->zoom_direction), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Zoom direction"), -1);
	auto *zoom = gtk_check_button_new_with_mnemonic(_("_Zoom"));
	gtk_widget_set_tooltip_text(zoom, _("Zoom in from the whole image, or out until all of its corners are visible"));
	const auto set_zoom = [zoom, ew]()
		{
		options->slideshow.motion = gtk_check_button_get_active(GTK_CHECK_BUTTON(zoom))
		                          ? static_cast<gint>(gtk_drop_down_get_selected(GTK_DROP_DOWN(ew->zoom_direction))) + 1 : SLIDE_MOTION_NONE;
		};
	ew->refresh.emplace_back([zoom, ew]()
		{
		const gint mode = options->slideshow.motion;
		gtk_check_button_set_active(GTK_CHECK_BUTTON(zoom), mode != SLIDE_MOTION_NONE);
		// Remember the direction while zooming is off.
		if (mode != SLIDE_MOTION_NONE) gtk_drop_down_set_selected(GTK_DROP_DOWN(ew->zoom_direction), mode - 1);
		gtk_widget_set_sensitive(ew->zoom_direction, mode != SLIDE_MOTION_NONE);
		});
	connect(ew, zoom, "toggled", set_zoom);
	connect(ew, ew->zoom_direction, "notify::selected", set_zoom);
	const auto zooming = []() { return options->slideshow.motion != SLIDE_MOTION_NONE; };

	add_row(zoom, scale_new(ew, _("Zoom strength"), _("%.0f %%"), SLIDE_MOTION_STRENGTH_MIN, SLIDE_MOTION_STRENGTH_MAX, 1, 1,
	                        &slideshow.motion_strength, zooming));
	add_row(gtk_label_new(nullptr), ew->zoom_direction);
	auto *pan = check_new(ew, _("_Pan while zooming"), _("Zoom towards or away from a random corner area instead of the center"), &slideshow.motion_pan);
	ew->refresh.emplace_back([pan, zooming]() { gtk_widget_set_sensitive(pan, zooming()); });
	add_row(pan, scale_new(ew, _("Pan strength"), _("%.0f %%"), SLIDE_MOTION_PAN_MIN, SLIDE_MOTION_PAN_MAX, 5, 1,
	                       &slideshow.motion_pan_strength, [zooming]() { return zooming() && options->slideshow.motion_pan; }));
	add_row(check_new(ew, _("_Glide"), _("Move sideways or vertically"), &slideshow.motion_glide),
	        scale_new(ew, _("Glide distance"), _("%.0f %%"), SLIDE_MOTION_GLIDE_MIN, SLIDE_MOTION_GLIDE_MAX, 1, 1,
	                  &slideshow.motion_glide_strength, []() { return options->slideshow.motion_glide != FALSE; }));
	add_row(check_new(ew, _("_Tilt"), _("Rotate slightly, like a crooked picture on a wall"), &slideshow.motion_tilt),
	        scale_new(ew, _("Tilt angle"), _("%.0f°"), SLIDE_MOTION_TILT_MIN, SLIDE_MOTION_TILT_MAX, 1, 1,
	                  &slideshow.motion_tilt_angle, []() { return options->slideshow.motion_tilt != FALSE; }));
	add_row(check_new(ew, _("_3D tilt"), _("Turn in depth, so that one side comes closer"), &slideshow.motion_tilt_3d),
	        scale_new(ew, _("3D tilt angle"), _("%.0f°"), SLIDE_MOTION_TILT_3D_MIN, SLIDE_MOTION_TILT_3D_MAX, 1, 1,
	                  &slideshow.motion_tilt_3d_angle, []() { return options->slideshow.motion_tilt_3d != FALSE; }));
	auto *fill = check_new(ew, _("_Fill edges"), _("Enlarge tilted and gliding images just enough to hide the background at their edges. Not used together with Photo size."), &slideshow.motion_fill);
	ew->refresh.emplace_back([fill]() { gtk_widget_set_sensitive(fill, !options->slideshow.fit); });
	gtk_box_append(GTK_BOX(box), fill);
	gtk_box_append(GTK_BOX(box), check_new(ew, _("Use _all selected effects on every image"), _("Otherwise each image gets a random mix of the selected effects"), &slideshow.motion_combine));

	gtk_box_append(GTK_BOX(box), heading_new(_("Slides")));
	grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(grid), SPACING);
	gtk_grid_set_column_spacing(GTK_GRID(grid), BORDER);
	gtk_box_append(GTK_BOX(box), grid);
	const auto add_slide_row = [grid, &row](const char *text, GtkWidget *control)
		{
		auto *label = gtk_label_new(text);
		gtk_widget_set_halign(label, GTK_ALIGN_START);
		gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
		gtk_grid_attach(GTK_GRID(grid), control, 1, row, 1, 1);
		++row;
		};
	add_slide_row(_("Display time"), scale_new(ew, _("Display time"), _("%.1f s"), 10, std::max(300, slideshow.delay), 5, SLIDESHOW_SUBSECOND_PRECISION,
	                                           &slideshow.delay, []() { return true; }));
	gtk_grid_attach(GTK_GRID(grid), check_new(ew, _("P_hoto size"), _("Show every photo at this part of the screen, also small ones, with space for its corners"), &slideshow.fit), 0, row, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), scale_new(ew, _("Photo size"), _("%.0f %%"), SLIDESHOW_FIT_MIN, SLIDESHOW_FIT_MAX, 1, 1,
	                                          &slideshow.fit_size, []() { return options->slideshow.fit != FALSE; }), 1, row, 1, 1);
	++row;
	auto *transition = gtk_drop_down_new_from_strings(slideshow_transition_names());
	gtk_accessible_update_property(GTK_ACCESSIBLE(transition), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Transition"), -1);
	ew->refresh.emplace_back([transition]() { gtk_drop_down_set_selected(GTK_DROP_DOWN(transition), options->slideshow.transition); });
	connect(ew, transition, "notify::selected", [transition]() { options->slideshow.transition = gtk_drop_down_get_selected(GTK_DROP_DOWN(transition)); });
	add_slide_row(_("Transition"), transition);
	add_slide_row(_("Transition length"), scale_new(ew, _("Transition length"), _("%.2f s"), 50, 5000, 50, 1000,
	                                                &slideshow.transition_duration, []() { return options->slideshow.transition != GTK_STACK_TRANSITION_TYPE_NONE; }));

	auto *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, SPACING);
	gtk_widget_set_margin_top(buttons, SPACING);
	gtk_box_append(GTK_BOX(box), buttons);
	button_new(ew, buttons, _("_Reset"), _("Restore the default movement, display time, photo size and transition"), reset);
	auto *next = button_new(ew, buttons, _("_Next image"), _("Show the next image, or start the slideshow"), next_photo);
	gtk_widget_add_css_class(next, "suggested-action");

	return box;
}

} // namespace

const char *const *slideshow_transition_names()
{
	static const char *const names[] = {
		_("None"), _("Cross-fade"), _("Slide right"), _("Slide left"), _("Slide up"), _("Slide down"),
		_("Slide left/right"), _("Slide up/down"),
		_("Over up"), _("Over down"), _("Over left"), _("Over right"),
		_("Under up"), _("Under down"), _("Under left"), _("Under right"),
		_("Over up/down"), _("Over down/up"), _("Over left/right"), _("Over right/left"),
		_("Rotate left"), _("Rotate right"), _("Rotate left/right"), nullptr
	};
	static_assert(G_N_ELEMENTS(names) == GTK_STACK_TRANSITION_TYPE_ROTATE_LEFT_RIGHT + 2);
	return names;
}

void slideshow_effects_update_parent(LayoutWindow *lw)
{
	if (!effects || !layout_valid(&lw)) return;
	effects->lw = lw;
	gtk_window_set_transient_for(GTK_WINDOW(effects->window), GTK_WINDOW(lw->full_screen ? lw->full_screen->window : lw->window));
}

void slideshow_effects_show(LayoutWindow *lw)
{
	if (!layout_valid(&lw)) return;
	if (!effects)
		{
		effects = new EffectsWindow;
		effects->window = gtk_window_new();
		gtk_window_set_title(GTK_WINDOW(effects->window), _("Slideshow effects"));
		gtk_window_set_resizable(GTK_WINDOW(effects->window), FALSE);
		gtk_window_set_child(GTK_WINDOW(effects->window), effects_new(effects));
		effects->show_options();
		show_notice(effects);
		g_signal_connect_object(gtk_widget_get_settings(effects->window), "notify::gtk-enable-animations",
		                        G_CALLBACK(+[](GObject *, GParamSpec *, gpointer) { if (effects) show_notice(effects); }),
		                        effects->window, GConnectFlags(0));

		auto *keys = gtk_event_controller_key_new();
		g_signal_connect(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint key, guint, GdkModifierType, gpointer) -> gboolean
			{
			if (key != GDK_KEY_Escape) return FALSE;
			gtk_window_close(GTK_WINDOW(effects->window));
			return TRUE;
			}), nullptr);
		gtk_widget_add_controller(effects->window, keys);
		g_signal_connect(effects->window, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer)
			{
			save_options(options);
			delete std::exchange(effects, nullptr);
			}), nullptr);
		}
	slideshow_effects_update_parent(lw);
	// Other actions can change the options while the window is open.
	effects->show_options();
	effects->applied = options->slideshow;
	gtk_window_present(GTK_WINDOW(effects->window));
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */

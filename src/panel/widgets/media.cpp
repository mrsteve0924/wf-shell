#include "media.hpp"
#include <algorithm>
#include <gtkmm/tooltip.h>
#include <pangomm/layout.h>

void WayfireMedia::init(Gtk::Box *container)
{
    backend = MediaTracking::acquire();
    const int icon_size = backend->get_state().icon_size;

    const int max_width_chars = std::max(1, max_width_chars_opt.value());

    box.add_css_class("media");
    box.set_valign(Gtk::Align::CENTER);

    album_art.add_css_class("albumart");
    album_art.set_overflow(Gtk::Overflow::HIDDEN);
    album_art.set_size_request(icon_size, icon_size);
    album_art.set_pixel_size(icon_size);
    album_art.set_from_icon_name("audio-x-generic-symbolic");
    album_art.set_valign(Gtk::Align::CENTER);
    album_art.set_halign(Gtk::Align::CENTER);

    text_box.set_valign(Gtk::Align::CENTER);

    track_label.add_css_class("track");
    track_label.set_xalign(0.0);
    track_label.set_ellipsize(Pango::EllipsizeMode::END);
    track_label.set_max_width_chars(max_width_chars);

    position_label.add_css_class("position");
    position_label.set_xalign(0.0);

    text_box.append(track_label);
    text_box.append(position_label);

    box.append(album_art);
    box.append(text_box);

#ifdef HAVE_PULSE
    if (volume_controls_opt.value())
    {
        volume_controls = std::make_unique<WayfireVolume>();
        volume_controls->init_with_content(container, box,
            [this] (bool open)
        {
            set_width_locked(open);
        });

        volume_controls->set_content_visible(
            false, show_when_inactive_opt.value());

        show_when_inactive_opt.set_callback([this] ()
        {
            update_layout();
        });
    } else
#endif
    {
        container->append(box);
    }

    box.set_has_tooltip(true);
    box.signal_query_tooltip().connect(
        [this] (int, int, bool,
                const Glib::RefPtr<Gtk::Tooltip>& tooltip)
    {
        const auto text = build_tooltip(backend->get_state());

        if (text.empty())
        {
            return false;
        }

        tooltip->set_text(text);
        return true;
    }, false);

    box.hide();
    max_width_chars_opt.set_callback([this] ()
    {
        if (!width_locked)
        {
            track_label.set_max_width_chars(
                std::max(1, max_width_chars_opt.value()));
        }

        const auto state = backend->get_state();
        update_track_label(state.track);
        box.trigger_tooltip_query();
    });

    auto layout_changed = [this] ()
    {
#ifdef HAVE_PULSE
        if (volume_controls)
        {
            volume_controls->close_popover();
        }

#endif

        update_layout();
        box.trigger_tooltip_query();
    };

    show_album_art_opt.set_callback(layout_changed);
    show_track_opt.set_callback(layout_changed);
    show_position_opt.set_callback(layout_changed);
    layout_opt.set_callback(layout_changed);

    auto tooltip_changed = [this] ()
    {
        box.trigger_tooltip_query();
    };

    tooltip_track_opt.set_callback(tooltip_changed);
    tooltip_album_opt.set_callback(tooltip_changed);
    tooltip_position_opt.set_callback(tooltip_changed);

    update_layout();

    backend_changed = backend->signal_changed().connect([this] ()
    {
        update_display();
    });

    // A newly attached monitor gets the current snapshot immediately.
    update_display();
}

WayfireMedia::~WayfireMedia()
{
#ifdef HAVE_PULSE
    show_when_inactive_opt.set_callback({});
#endif

    max_width_chars_opt.set_callback({});
    show_album_art_opt.set_callback({});
    show_track_opt.set_callback({});
    show_position_opt.set_callback({});
    layout_opt.set_callback({});
    tooltip_track_opt.set_callback({});
    tooltip_album_opt.set_callback({});
    tooltip_position_opt.set_callback({});

    backend_changed.disconnect();
    backend.reset();
}

void WayfireMedia::set_width_locked(bool locked)
{
    if (locked == width_locked)
    {
        return;
    }

    if (locked)
    {
        const int width = text_box.get_width();

        if (!box.get_visible() ||
            !text_box.get_visible() || (width <= 0))
        {
            return;
        }

        text_box.set_size_request(width, -1);

        // Preserve individual label widths in inline mode.
        if (layout_opt.value() == "inline")
        {
            if (track_label.get_visible())
            {
                track_label.set_size_request(
                    track_label.get_width(), -1);
            }

            if (position_label.get_visible())
            {
                position_label.set_size_request(
                    position_label.get_width(), -1);
            }
        }

        track_label.set_max_width_chars(1);

        position_label.set_ellipsize(Pango::EllipsizeMode::END);
        position_label.set_max_width_chars(1);
    } else
    {
        text_box.set_size_request(-1, -1);
        track_label.set_size_request(-1, -1);
        position_label.set_size_request(-1, -1);

        track_label.set_max_width_chars(
            std::max(1, max_width_chars_opt.value()));

        position_label.set_max_width_chars(-1);
        position_label.set_ellipsize(Pango::EllipsizeMode::NONE);
    }

    width_locked = locked;
}

void WayfireMedia::update_layout()
{
    const bool show_art   = show_album_art_opt.value();
    const bool show_track = show_track_opt.value();
    const bool show_position = show_position_opt.value();
    const bool inline_layout = layout_opt.value() == "inline";

    const bool has_components =
        show_art || show_track || show_position;

    const bool visible =
        backend->get_state().visible && has_components;

    text_box.set_orientation(inline_layout ?
        Gtk::Orientation::HORIZONTAL :
        Gtk::Orientation::VERTICAL);

    text_box.set_spacing(inline_layout ? 8 : 0);

    album_art.set_visible(show_art);
    track_label.set_visible(show_track);
    position_label.set_visible(show_position);

    text_box.set_visible(show_track || show_position);

#ifdef HAVE_PULSE
    if (volume_controls)
    {
        volume_controls->set_content_visible(
            visible,
            has_components && show_when_inactive_opt.value());
        return;
    }

#endif

    box.set_visible(visible);
}

void WayfireMedia::update_track_label(const std::string& track)
{
    const int max_width_chars   = std::max(1, max_width_chars_opt.value());
    Glib::ustring display_track = track;

    if (display_track.size() >
        static_cast<std::size_t>(max_width_chars))
    {
        display_track = display_track.substr(
            0, max_width_chars - 1) + "…";
    }

    track_label.set_text(display_track);
}

std::string WayfireMedia::build_tooltip(const MediaTracking::State& state)
{
    const int max_width_chars = std::max(1, max_width_chars_opt.value());
    const auto track_mode     = tooltip_track_opt.value();

    const auto layout = track_label.get_layout();

    const bool truncated =
        (Glib::ustring(state.track).size() >
            static_cast<std::size_t>(max_width_chars)) ||
        (layout && layout->is_ellipsized());

    std::string tooltip;

    auto append_line = [&tooltip] (const std::string& line)
    {
        if (line.empty())
        {
            return;
        }

        if (!tooltip.empty())
        {
            tooltip += "\n";
        }

        tooltip += line;
    };

    if ((track_mode == "always") ||
        ((track_mode == "auto") &&
         (!show_track_opt.value() || truncated)))
    {
        append_line(state.track);
    }

    if (tooltip_album_opt.value())
    {
        append_line(state.tooltip.empty() ?
            "No album info" : state.tooltip);
    }

    if (tooltip_position_opt.value())
    {
        append_line(state.position);
    }

    return tooltip;
}

void WayfireMedia::update_display()
{
    // Copy the snapshot so every field belongs to the same update.
    const auto state = backend->get_state();

    if (state.track != displayed.track)
    {
        update_track_label(state.track);
    }

    if (state.icon_size != displayed.icon_size)
    {
        album_art.set_size_request(state.icon_size, state.icon_size);
        album_art.set_pixel_size(state.icon_size);
    }

    if (state.position != displayed.position)
    {
        position_label.set_markup(
            "<span font_features='tnum=1'>" +
            state.position + "</span>");
    }

    if ((state.tooltip != displayed.tooltip) ||
        (state.track != displayed.track) ||
        (tooltip_position_opt.value() &&
         (state.position != displayed.position)))
    {
        box.trigger_tooltip_query();
    }

    if (state.artwork != displayed.artwork)
    {
        if (state.artwork)
        {
            album_art.set(state.artwork);
        } else
        {
            album_art.set_from_icon_name("audio-x-generic-symbolic");
        }
    }

    if ((state.playing != displayed.playing) ||
        (state.visible != displayed.visible))
    {
        box.remove_css_class("playing");
        box.remove_css_class("paused");

        if (state.visible)
        {
            box.add_css_class(
                state.playing ? "playing" : "paused");
        }
    }

    if (state.visible != displayed.visible)
    {
        update_layout();
    }

    displayed = state;
}

#include "media.hpp"
#include <algorithm>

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

    container->append(box);

    box.hide();
    max_width_chars_opt.set_callback([this] ()
    {
        track_label.set_max_width_chars(
            std::max(1, max_width_chars_opt.value()));

        const auto state = backend->get_state();
        update_track_label(state.track);
        update_tooltip(state.track, state.tooltip);
    });

    backend_changed = backend->signal_changed().connect([this] ()
    {
        update_display();
    });

    // A newly attached monitor gets the current snapshot immediately.
    update_display();
}

WayfireMedia::~WayfireMedia()
{
    max_width_chars_opt.set_callback({});
    backend_changed.disconnect();
    backend.reset();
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

void WayfireMedia::update_tooltip(const std::string& track,
    const std::string& album_info)
{
    const int max_width_chars = std::max(1, max_width_chars_opt.value());
    std::string tooltip;

    if (Glib::ustring(track).size() >
        static_cast<std::size_t>(max_width_chars))
    {
        tooltip = track;
    }

    if (!tooltip.empty())
    {
        tooltip += "\n";
    }

    tooltip += album_info.empty() ? "No album info" : album_info;

    box.set_tooltip_text(tooltip);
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
        (state.track != displayed.track))
    {
        update_tooltip(state.track, state.tooltip);
    }

    if (state.artwork != displayed.artwork)
    {
        if (state.artwork)
        {
            album_art.set(state.artwork);
        } else
        {
            album_art.clear();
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
        box.set_visible(state.visible);
    }

    displayed = state;
}

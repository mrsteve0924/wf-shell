#pragma once

#include "../widget.hpp"
#include "media-tracking.hpp"
#include <gtkmm/image.h>
#include <gtkmm/label.h>
#include <memory>
#include <wf-option-wrap.hpp>

class WayfireMedia : public WayfireWidget
{
    Gtk::Box box{Gtk::Orientation::HORIZONTAL, 5};
    Gtk::Box text_box{Gtk::Orientation::VERTICAL};

    Gtk::Image album_art;
    Gtk::Label track_label;
    Gtk::Label position_label;

    std::shared_ptr<MediaTracking> backend;
    sigc::connection backend_changed;
    MediaTracking::State displayed;
    WfOption<int> max_width_chars_opt{"panel/media_max_width_chars"};
    WfOption<bool> show_album_art_opt{"panel/media_show_album_art"};
    WfOption<bool> show_track_opt{"panel/media_show_track"};
    WfOption<bool> show_position_opt{"panel/media_show_position"};
    WfOption<std::string> layout_opt{"panel/media_layout"};
    WfOption<std::string> tooltip_track_opt{"panel/media_tooltip_track"};
    WfOption<bool> tooltip_album_opt{"panel/media_tooltip_album"};
    WfOption<bool> tooltip_position_opt{"panel/media_tooltip_position"};

    void update_track_label(const std::string& track);
    std::string build_tooltip(const MediaTracking::State& state);
    void update_display();
    void update_layout();

  public:
    void init(Gtk::Box *container) override;
    ~WayfireMedia() override;
};

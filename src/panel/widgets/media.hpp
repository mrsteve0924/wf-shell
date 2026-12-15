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

    void update_track_label(const std::string& track);
    void update_tooltip(const std::string& track,
        const std::string& album_info);
    void update_display();

  public:
    void init(Gtk::Box *container) override;
    ~WayfireMedia() override;
};

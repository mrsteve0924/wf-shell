#pragma once

#include "mpris.hpp"
#include <gdkmm/texture.h>
#include <wf-option-wrap.hpp>

// Shared presentation data, retained only by media widget subscribers.
class MediaTracking : public std::enable_shared_from_this<MediaTracking>
{
  public:
    struct State
    {
        std::string track;
        std::string position;
        std::string tooltip;
        Glib::RefPtr<Gdk::Texture> artwork;
        bool visible  = false;
        bool playing  = false;
        int icon_size = 40;
    };

    static std::shared_ptr<MediaTracking> acquire();
    ~MediaTracking();

    const State& get_state() const;
    sigc::signal<void()>& signal_changed();

  private:
    MediaTracking() = default;
    MediaTracking(const MediaTracking&) = delete;
    MediaTracking& operator =(const MediaTracking&) = delete;
    void start();

    std::shared_ptr<MprisBackend> backend;
    sigc::connection player_updated;
    sigc::connection player_removed;
    sigc::connection preference_changed;
    sigc::connection seeked;

    State state;
    sigc::signal<void()> changed;
    void update_ignored_players();
    void update_icon_size();

    std::string active_player;
    std::string preferred_player;

    bool ignored_player(const std::string& name);
    void refresh_media(bool allow_filename = false,
        const std::string& changed_player  = {});

    sigc::connection position_timer;
    sigc::connection hide_timer;
    sigc::connection metadata_timer;
    sigc::connection metadata_refresh_timer;
    std::uint64_t metadata_refresh_request = 0;

    void schedule_metadata_refresh();
    void request_metadata_refresh();

    std::int64_t position_us = -1;
    std::int64_t duration_us = -1;
    std::int64_t position_timestamp = 0;

    double playback_rate = 1.0;
    bool playing = false;
    bool stopped = false;

    std::string current_track;
    std::uint64_t position_request = 0;

    std::int64_t current_position() const;
    void update_position_text(bool notify = true);
    void sync_position();
    void update_position_timer();

    std::string current_art_url;

    void update_album_art(const std::string& url,
        bool force = false);

    std::string ignored_players;
    WfOption<int> icon_size_opt{"panel/media_icon_size"};
    WfOption<std::string> ignored_players_opt{"panel/media_ignored_players"};
};

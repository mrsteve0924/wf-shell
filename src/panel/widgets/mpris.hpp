#pragma once

#include <gdkmm/texture.h>
#include <giomm/dbusproxy.h>
#include <sigc++/sigc++.h>
#include <memory>
#include <set>
#include <string>
#include <map>
#include <cstdint>
#include <wf-option-wrap.hpp>

// All backend operations and subscribers run on the panel's main context.
class MprisBackend : public std::enable_shared_from_this<MprisBackend>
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

    // One backend per wf-panel process, retained only by its subscribers.
    static std::shared_ptr<MprisBackend> acquire(bool track_media = true);
    ~MprisBackend();

    const State& get_state() const;
    sigc::signal<void()>& signal_changed();

    // Prefer an explicitly selected player over automatic playback priority.
    void prefer_player(const std::string& player);
    std::string get_active_player() const;

    // Player selection for playback controls.
    std::map<std::string, std::string> get_players() const;
    std::string get_player_status(const std::string& player) const;
    sigc::signal<void()>& signal_players_changed();
    void control_player(const std::string& player, const char *method,
        std::int64_t offset = 0);

  private:
    MprisBackend() = default;
    void enable_media_tracking();
    MprisBackend(const MprisBackend&) = delete;
    MprisBackend& operator =(const MprisBackend&) = delete;

    State state;
    sigc::signal<void()> changed;
    sigc::signal<void()> players_changed;
    bool players_ready = false;
    void notify_players_changed();

    Glib::RefPtr<Gio::DBus::Proxy> manager_proxy;
    sigc::connection owner_changed;

    std::set<std::string> changed_players;
    bool initial_names_pending = true;

    void start_mpris();
    void add_player(const std::string& name);
    void remove_player(const std::string& name);
    bool disconnect_player(const std::string& name);
    void update_ignored_players();
    void update_icon_size();

    struct MediaPlayer
    {
        Glib::RefPtr<Gio::DBus::Proxy> proxy;
        sigc::connection properties_changed;
        sigc::connection seeked;
        std::uint64_t generation = 0;
        std::uint64_t metadata_revision = 0;
    };

    std::map<std::string, MediaPlayer> player_proxies;
    std::uint64_t next_generation = 0;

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
    // These options are registered only on the media widget branch.
    std::unique_ptr<WfOption<int>> icon_size_opt;
    std::unique_ptr<WfOption<std::string>> ignored_players_opt;
};

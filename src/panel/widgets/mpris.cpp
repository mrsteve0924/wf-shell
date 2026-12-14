#include "mpris.hpp"
#include <glib.h>
#include <gio/gio.h>
#include <glibmm/main.h>
#include <gdkmm/pixbuf.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <algorithm>
#include <iomanip>
#include <sstream>
#include <tuple>
#include <vector>

namespace
{
using VariantPtr = std::unique_ptr<GVariant, decltype(&g_variant_unref)>;
const std::string player_prefix = "org.mpris.MediaPlayer2.";

bool is_playerctld(const std::string& name)
{
    const auto player = name.substr(player_prefix.length());
    return (player == "playerctld") ||
           (player.rfind("playerctld.", 0) == 0);
}

std::string get_playback_status(
    const Glib::RefPtr<Gio::DBus::Proxy>& proxy)
{
    if (!proxy)
    {
        return "";
    }

    VariantPtr status(
        g_dbus_proxy_get_cached_property(
            proxy->gobj(), "PlaybackStatus"),
        g_variant_unref);

    if (status && g_variant_is_of_type(
        status.get(), G_VARIANT_TYPE_STRING))
    {
        return g_variant_get_string(status.get(), nullptr);
    }

    return "";
}

// A stopped player may retain its track, or report that no track is loaded.
bool has_track(const Glib::RefPtr<Gio::DBus::Proxy>& proxy)
{
    if (!proxy)
    {
        return false;
    }

    VariantPtr metadata(g_dbus_proxy_get_cached_property(
        proxy->gobj(), "Metadata"), g_variant_unref);
    if (!metadata || !g_variant_is_of_type(
        metadata.get(), G_VARIANT_TYPE_VARDICT))
    {
        return false;
    }

    const gchar *id = nullptr;
    if (g_variant_lookup(metadata.get(), "mpris:trackid", "&o", &id))
    {
        if (g_strcmp0(id, "/org/mpris/MediaPlayer2/TrackList/NoTrack") == 0)
        {
            return false;
        }

        if (g_strcmp0(id, "/") != 0)
        {
            return true;
        }
    }

    const gchar *value = nullptr;
    for (const char *key : {"xesam:title", "xesam:url"})
    {
        if (g_variant_lookup(metadata.get(), key, "&s", &value) && *value)
        {
            return true;
        }
    }

    VariantPtr artists(g_variant_lookup_value(metadata.get(),
        "xesam:artist", G_VARIANT_TYPE_STRING_ARRAY), g_variant_unref);
    if (artists)
    {
        for (gsize i = 0; i < g_variant_n_children(artists.get()); ++i)
        {
            VariantPtr artist(g_variant_get_child_value(artists.get(), i),
                g_variant_unref);
            if (*g_variant_get_string(artist.get(), nullptr))
            {
                return true;
            }
        }
    }

    return false;
}

std::string format_time(std::int64_t microseconds)
{
    if (microseconds < 0)
    {
        return "--:--";
    }

    const auto seconds = microseconds / 1000000;

    std::ostringstream output;
    output << std::setfill('0');

    if (seconds >= 3600)
    {
        output << std::setw(2) << seconds / 3600 << ":";
    }

    output << std::setw(2) << (seconds / 60) % 60 <<
        ":" <<
        std::setw(2) << seconds % 60;

    return output.str();
}

bool is_filename_title(const std::string& title)
{
    const auto dot = title.find_last_of('.');

    if (dot == std::string::npos)
    {
        return false;
    }

    const auto extension = title.substr(dot);

    for (const char *ext :
     {".mp3", ".flac", ".ogg", ".opus", ".wav",
         ".m4a", ".aac", ".wma", ".mp4", ".mkv",
         ".avi", ".webm", ".aiff", ".ape"})
    {
        if (g_ascii_strcasecmp(extension.c_str(), ext) == 0)
        {
            return true;
        }
    }

    return false;
}
}

std::shared_ptr<MprisBackend> MprisBackend::acquire(bool track_media)
{
    static std::weak_ptr<MprisBackend> shared_backend;
    auto backend = shared_backend.lock();
    if (!backend)
    {
        backend = std::shared_ptr<MprisBackend>(new MprisBackend());
        shared_backend = backend;
        backend->start_mpris();
    }

    if (track_media)
    {
        backend->enable_media_tracking();
    }

    return backend;
}

void MprisBackend::enable_media_tracking()
{
    if (icon_size_opt)
    {
        return;
    }

    icon_size_opt = std::make_unique<WfOption<int>>("panel/media_icon_size");
    ignored_players_opt = std::make_unique<WfOption<std::string>>(
        "panel/media_ignored_players");
    state.icon_size = std::max(1, icon_size_opt->value());
    ignored_players = ignored_players_opt->value();

    const auto alive = weak_from_this();
    icon_size_opt->set_callback([alive] ()
    {
        if (auto self = alive.lock())
        {
            self->update_icon_size();
        }
    });

    ignored_players_opt->set_callback([alive] ()
    {
        if (auto self = alive.lock())
        {
            self->update_ignored_players();
        }
    });

    refresh_media();
}

const MprisBackend::State& MprisBackend::get_state() const
{
    return state;
}

sigc::signal<void()>& MprisBackend::signal_changed()
{
    return changed;
}

void MprisBackend::prefer_player(const std::string& player)
{
    const auto name = player_prefix + player;
    if (!player_proxies.count(name) || ignored_player(name))
    {
        return;
    }

    preferred_player = name;
    refresh_media();
}

std::string MprisBackend::get_active_player() const
{
    return active_player.empty() ? std::string() :
           active_player.substr(player_prefix.length());
}

std::map<std::string, std::string> MprisBackend::get_players() const
{
    std::map<std::string, std::string> players;
    if (!players_ready)
    {
        return players;
    }

    for (const auto& [name, player] : player_proxies)
    {
        const auto status = get_playback_status(player.proxy);
        if ((status == "Playing") || (status == "Paused") ||
            (status == "Stopped"))
        {
            players.emplace(name.substr(player_prefix.length()), status);
        }
    }

    return players;
}

std::string MprisBackend::get_player_status(const std::string& player) const
{
    auto it = player_proxies.find(player_prefix + player);
    return it == player_proxies.end() ? "" : get_playback_status(it->second.proxy);
}

sigc::signal<void()>& MprisBackend::signal_players_changed()
{
    return players_changed;
}

void MprisBackend::notify_players_changed()
{
    // Wait for initial discovery to complete before choosing a player.
    // Otherwise a paused player might be selected before a playing one.
    if (!players_ready)
    {
        if (initial_names_pending)
        {
            return;
        }

        for (const auto& [name, player] : player_proxies)
        {
            if (!player.proxy)
            {
                return;
            }
        }

        players_ready = true;
    }

    players_changed.emit();
}

void MprisBackend::control_player(const std::string& player,
    const char *method, std::int64_t offset)
{
    auto it = player_proxies.find(player_prefix + player);
    if ((it == player_proxies.end()) || !it->second.proxy)
    {
        return;
    }

    GVariant *parameters = nullptr;
    if (g_strcmp0(method, "Seek") == 0)
    {
        parameters = g_variant_new("(x)", static_cast<gint64>(offset));
    }

    // No widget or backend pointer is captured by the completion callback.
    g_dbus_proxy_call(it->second.proxy->gobj(), method, parameters,
        G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, nullptr,
        [] (GObject *source, GAsyncResult *result, gpointer)
    {
        GError *error = nullptr;
        VariantPtr reply(g_dbus_proxy_call_finish(G_DBUS_PROXY(source),
            result, &error), g_variant_unref);
        if (error)
        {
            g_warning("Media control failed: %s", error->message);
            g_clear_error(&error);
        }
    }, nullptr);
}

MprisBackend::~MprisBackend()
{
    position_timer.disconnect();
    hide_timer.disconnect();
    metadata_timer.disconnect();
    metadata_refresh_timer.disconnect();
    owner_changed.disconnect();

    for (auto& [name, player] : player_proxies)
    {
        player.properties_changed.disconnect();
        player.seeked.disconnect();
    }
}

bool MprisBackend::ignored_player(const std::string& name)
{
    const auto player = name.substr(player_prefix.length());

    std::istringstream stream(ignored_players);
    std::string ignored;

    while (std::getline(stream, ignored, ','))
    {
        // Remove leading and trailing whitespace.
        const auto first = ignored.find_first_not_of(" \t");
        const auto last  = ignored.find_last_not_of(" \t");

        if (first == std::string::npos)
        {
            continue;
        }

        ignored = ignored.substr(first, last - first + 1);

        if ((player == ignored) ||
            (player.rfind(ignored + ".", 0) == 0))
        {
            return true;
        }
    }

    return false;
}

void MprisBackend::add_player(const std::string& name)
{
    // Ignore the playerctld proxy for both widgets.
    if (is_playerctld(name))
    {
        return;
    }

    auto [it, inserted] = player_proxies.try_emplace(name);
    if (!inserted)
    {
        return;
    }

    g_message("Media: discovered player %s", name.c_str());

    auto& player = it->second;
    player.generation = ++next_generation;

    const auto generation = player.generation;
    auto alive = weak_from_this();

    Gio::DBus::Proxy::create_for_bus(
        Gio::DBus::BusType::SESSION,
        name,
        "/org/mpris/MediaPlayer2",
        "org.mpris.MediaPlayer2.Player",
        [this, alive, name, generation]
        (const Glib::RefPtr<Gio::AsyncResult>& result)
    {
        auto self = alive.lock();
        try {
            auto proxy = Gio::DBus::Proxy::create_for_bus_finish(result);

            if (!self)
            {
                return;
            }

            auto it = player_proxies.find(name);

            if ((it == player_proxies.end()) ||
                (it->second.generation != generation))
            {
                return;
            }

            it->second.proxy = proxy;

            it->second.properties_changed =
                proxy->signal_properties_changed().connect(
                    [this, alive, name] (
                        const Gio::DBus::Proxy::MapChangedProperties& properties,
                        const std::vector<Glib::ustring>& invalidated)
            {
                auto self = alive.lock();
                if (!self)
                {
                    return;
                }

                auto it = player_proxies.find(name);
                if (it == player_proxies.end())
                {
                    return;
                }

                if (properties.count("Metadata") ||
                    (std::find(invalidated.begin(), invalidated.end(),
                        Glib::ustring("Metadata")) != invalidated.end()))
                {
                    ++it->second.metadata_revision;
                }

                if (properties.count("PlaybackStatus") || !invalidated.empty())
                {
                    notify_players_changed();
                }

                if (properties.count("Metadata") ||
                    properties.count("PlaybackStatus") ||
                    properties.count("Rate") ||
                    !invalidated.empty())
                {
                    refresh_media(false, name);
                }
            });

            it->second.seeked =
                proxy->signal_signal().connect(
                    [this, alive, name] (
                        const Glib::ustring& sender_name,
                        const Glib::ustring& signal_name,
                        const Glib::VariantContainerBase& params)
            {
                auto self = alive.lock();
                if (!self || (signal_name != "Seeked") ||
                    (name != active_player) ||
                    metadata_timer.connected())
                {
                    return;
                }

                if (params.get_n_children() != 1)
                {
                    return;
                }

                auto value = params.get_child(0);

                if (!g_variant_is_of_type(
                    value.gobj(), G_VARIANT_TYPE_INT64))
                {
                    return;
                }

                ++position_request;

                position_us = g_variant_get_int64(value.gobj());
                position_timestamp = g_get_monotonic_time();

                update_position_text();
            });

            g_message("Media: connected to player %s", name.c_str());

            notify_players_changed();
            refresh_media();
        } catch (const Glib::Error& error)
        {
            if (self)
            {
                auto it = player_proxies.find(name);
                if ((it != player_proxies.end()) &&
                    (it->second.generation == generation))
                {
                    // Do not retain a failed pending connection.
                    disconnect_player(name);
                    g_warning("Media: player connection failed: %s",
                        error.what());
                    notify_players_changed();
                    refresh_media();
                }
            }
        }
    }, {}, Gio::DBus::ProxyFlags::DO_NOT_AUTO_START |
        Gio::DBus::ProxyFlags::GET_INVALIDATED_PROPERTIES);
}

void MprisBackend::remove_player(const std::string& name)
{
    if (disconnect_player(name))
    {
        notify_players_changed();
        refresh_media();
    }
}

bool MprisBackend::disconnect_player(const std::string& name)
{
    auto it = player_proxies.find(name);
    if (it == player_proxies.end())
    {
        return false;
    }

    it->second.properties_changed.disconnect();
    it->second.seeked.disconnect();
    player_proxies.erase(it);

    if (name == preferred_player)
    {
        preferred_player.clear();
    }

    // A new owner of the same bus name is a different player instance.
    if (name == active_player)
    {
        ++position_request;
        active_player.clear();
    }

    g_message("Media: removed player %s", name.c_str());

    return true;
}

void MprisBackend::update_ignored_players()
{
    const std::string ignored = ignored_players_opt->value();
    if (ignored == ignored_players)
    {
        return;
    }

    // This option affects automatic media widget selection only.
    // The volume popover can still explicitly select any real player.
    ignored_players = ignored;
    refresh_media();
}

void MprisBackend::update_icon_size()
{
    const int size = std::max(1, icon_size_opt->value());

    if (size == state.icon_size)
    {
        return;
    }

    state.icon_size = size;
    update_album_art(current_art_url, true);
    changed.emit();
}

void MprisBackend::start_mpris()
{
    auto alive = weak_from_this();

    Gio::DBus::Proxy::create_for_bus(
        Gio::DBus::BusType::SESSION,
        "org.freedesktop.DBus",
        "/org/freedesktop/DBus",
        "org.freedesktop.DBus",
        [this, alive] (const Glib::RefPtr<Gio::AsyncResult>& result)
    {
        auto self = alive.lock();
        try {
            auto proxy = Gio::DBus::Proxy::create_for_bus_finish(result);

            if (!self)
            {
                return;
            }

            manager_proxy = proxy;

            g_message("Media: connected to session D-Bus");

            // Monitor players connecting and disconnecting.
            owner_changed = proxy->signal_signal().connect(
                [this, alive] (const Glib::ustring& sender_name,
                               const Glib::ustring& signal_name,
                               const Glib::VariantContainerBase& params)
            {
                auto self = alive.lock();
                if (!self || (signal_name != "NameOwnerChanged"))
                {
                    return;
                }

                Glib::Variant<std::string> name;
                Glib::Variant<std::string> old_owner;
                Glib::Variant<std::string> new_owner;

                params.get_child(name, 0);
                params.get_child(old_owner, 1);
                params.get_child(new_owner, 2);

                const auto player = name.get();

                if (player.rfind("org.mpris.MediaPlayer2.", 0) != 0)
                {
                    return;
                }

                if (initial_names_pending)
                {
                    changed_players.insert(player);
                }

                if (!old_owner.get().empty())
                {
                    remove_player(player);
                }

                if (!new_owner.get().empty())
                {
                    add_player(player);
                }
            });

            // Discover players already running.
            proxy->call("ListNames",
                [this, alive, proxy]
                (const Glib::RefPtr<Gio::AsyncResult>& result)
            {
                auto self = alive.lock();
                try {
                    auto reply = proxy->call_finish(result);

                    if (!self)
                    {
                        return;
                    }

                    Glib::Variant<std::vector<std::string>> names;
                    reply.get_child(names, 0);

                    for (const auto& name : names.get())
                    {
                        if ((name.rfind("org.mpris.MediaPlayer2.", 0) == 0) &&
                            !changed_players.count(name))
                        {
                            add_player(name);
                        }
                    }
                } catch (const Glib::Error& error)
                {
                    if (self)
                    {
                        g_warning("Media: ListNames failed: %s",
                            error.what());
                    }
                }

                if (self)
                {
                    initial_names_pending = false;
                    changed_players.clear();
                    notify_players_changed();
                }
            });
        } catch (const Glib::Error& error)
        {
            if (self)
            {
                g_warning("Media: D-Bus connection failed: %s",
                    error.what());
            }
        }
    });
}

void MprisBackend::refresh_media(bool allow_filename,
    const std::string& changed_player)
{
    // The volume widget does not need artwork, metadata or position polling.
    if (!icon_size_opt)
    {
        return;
    }

    auto selected = player_proxies.end();
    int best_rank = 0;

    // Honor an explicit selection before applying automatic playback priority.
    // A stopped player is eligible only when explicitly selected and has a track.
    for (auto it = player_proxies.begin();
         it != player_proxies.end(); ++it)
    {
        if (ignored_player(it->first))
        {
            continue;
        }

        const auto status =
            get_playback_status(it->second.proxy);

        if ((it->first == preferred_player) &&
            ((status == "Playing") || (status == "Paused") ||
             ((status == "Stopped") && has_track(it->second.proxy))))
        {
            selected = it;
            break;
        }

        int rank = 0;

        if (status == "Playing")
        {
            rank = 2;
        } else if (status == "Paused")
        {
            rank = 1;
        }

        if ((rank > best_rank) ||
            ((rank > 0) && (rank == best_rank) &&
             (it->first == active_player)))
        {
            selected  = it;
            best_rank = rank;
        }
    }

    // A background player may change priority, but if the active player
    // remains selected, its metadata and position do not need refreshing.
    if (!changed_player.empty() && (changed_player != active_player) &&
        (selected != player_proxies.end()) && (selected->first == active_player))
    {
        return;
    }

    if (selected == player_proxies.end())
    {
        metadata_timer.disconnect();
        metadata_refresh_timer.disconnect();
        ++metadata_refresh_request;

        ++position_request;

        active_player.clear();
        current_track.clear();

        playing     = false;
        stopped     = false;
        position_us = -1;
        duration_us = -1;

        position_timer.disconnect();

        // Allow brief playback transitions without hiding the widget.
        if (state.visible && !hide_timer.connected())
        {
            hide_timer = Glib::signal_timeout().connect(
                [this, alive = weak_from_this()] ()
            {
                auto self = alive.lock();
                if (!self)
                {
                    return false;
                }

                state.visible = false;
                current_art_url.clear();
                state.artwork.reset();
                changed.emit();

                return false;
            }, 250);
        }

        return;
    }

    // Playback resumed before the widget was hidden.
    hide_timer.disconnect();

    const bool player_changed =
        active_player != selected->first;

    auto proxy = selected->second.proxy;

    VariantPtr metadata(
        g_dbus_proxy_get_cached_property(
            proxy->gobj(), "Metadata"),
        g_variant_unref);

    std::string artist;
    std::string title;

    if (metadata && g_variant_is_of_type(
        metadata.get(), G_VARIANT_TYPE_VARDICT))
    {
        const gchar *value = nullptr;

        if (g_variant_lookup(
            metadata.get(), "xesam:title", "&s", &value))
        {
            title = value;
        }

        VariantPtr artists(
            g_variant_lookup_value(
                metadata.get(),
                "xesam:artist",
                G_VARIANT_TYPE_STRING_ARRAY),
            g_variant_unref);

        if (artists)
        {
            for (gsize i = 0;
                 i < g_variant_n_children(artists.get()); ++i)
            {
                VariantPtr entry(
                    g_variant_get_child_value(artists.get(), i),
                    g_variant_unref);

                if (!artist.empty())
                {
                    artist += ", ";
                }

                artist += g_variant_get_string(
                    entry.get(), nullptr);
            }
        }
    }

    // Allow metadata to settle when playback starts or
    // when the player reports a provisional filename.
    if (!allow_filename &&
        (!state.visible ||
         (artist.empty() &&
          (title.empty() || is_filename_title(title)))))
    {
        ++position_request;
        position_timer.disconnect();

        if (!metadata_timer.connected())
        {
            metadata_timer = Glib::signal_timeout().connect(
                [this, alive = weak_from_this()] ()
            {
                if (auto self = alive.lock())
                {
                    refresh_media(true);
                }

                return false;
            }, 250);
        }

        return;
    }

    if (!allow_filename)
    {
        metadata_timer.disconnect();
    }

    active_player = selected->first;
    std::string track;

    if (!artist.empty() && !title.empty())
    {
        track = artist + " - " + title;
    } else if (!title.empty())
    {
        track = title;
    } else if (!artist.empty())
    {
        track = artist;
    } else
    {
        track = "Unknown track";
    }

    state.track = track;

    std::string track_id;
    std::string art_url;
    std::string album;
    std::string date;
    duration_us = -1;

    if (metadata && g_variant_is_of_type(
        metadata.get(), G_VARIANT_TYPE_VARDICT))
    {
        const gchar *id = nullptr;
        gint64 length   = -1;

        if (g_variant_lookup(
            metadata.get(), "mpris:trackid", "&o", &id))
        {
            track_id = id;
        }

        if (g_variant_lookup(
            metadata.get(), "mpris:length", "x", &length))
        {
            duration_us = length;
        }

        const gchar *art = nullptr;

        if (g_variant_lookup(
            metadata.get(), "mpris:artUrl", "&s", &art))
        {
            art_url = art;
        }

        const gchar *album_value = nullptr;
        const gchar *date_value  = nullptr;

        if (g_variant_lookup(
            metadata.get(), "xesam:album", "&s", &album_value))
        {
            album = album_value;
        }

        if (g_variant_lookup(
            metadata.get(), "xesam:contentCreated", "&s", &date_value))
        {
            date = date_value;
        }
    }

    std::string tooltip = album;

    if (!date.empty())
    {
        if (!tooltip.empty())
        {
            tooltip += " | ";
        }

        tooltip += date;
    }

    state.tooltip = tooltip;

    const std::string track_key = track_id + "\n" + track;

    update_album_art(art_url,
        player_changed || (track_key != current_track));

    if (player_changed || (track_key != current_track))
    {
        position_us = -1;
    } else
    {
        position_us = current_position();
    }

    current_track = track_key;
    position_timestamp = g_get_monotonic_time();

    const auto status = get_playback_status(proxy);
    const bool playback_restarted = stopped && (status == "Playing");
    const bool playback_stopped   = !stopped && (status == "Stopped");
    playing = status == "Playing";
    stopped = status == "Stopped";

    if (player_changed || playback_restarted)
    {
        schedule_metadata_refresh();
    } else if (playback_stopped)
    {
        metadata_refresh_timer.disconnect();
        ++metadata_refresh_request;
    }

    state.playing = playing;

    playback_rate = 1.0;

    VariantPtr rate(
        g_dbus_proxy_get_cached_property(
            proxy->gobj(), "Rate"),
        g_variant_unref);

    if (rate && g_variant_is_of_type(
        rate.get(), G_VARIANT_TYPE_DOUBLE))
    {
        playback_rate = g_variant_get_double(rate.get());
    }

    update_position_text(false);
    update_position_timer();
    sync_position();

    state.visible = true;
    changed.emit();
}

void MprisBackend::schedule_metadata_refresh()
{
    metadata_refresh_timer.disconnect();
    ++metadata_refresh_request;

    // Give players time to publish newly generated artwork. This is a
    // one-shot refresh, not a periodic metadata poll.
    metadata_refresh_timer = Glib::signal_timeout().connect(
        [alive = weak_from_this()] ()
    {
        if (auto self = alive.lock())
        {
            self->request_metadata_refresh();
        }

        return false;
    }, 250);
}

void MprisBackend::request_metadata_refresh()
{
    const auto name = active_player;
    auto it = player_proxies.find(name);
    if ((it == player_proxies.end()) || !it->second.proxy)
    {
        return;
    }

    auto proxy = it->second.proxy;
    const auto generation = it->second.generation;
    const auto revision   = it->second.metadata_revision;
    const auto request    = metadata_refresh_request;
    auto alive = weak_from_this();

    using Parameters =
        Glib::Variant<std::tuple<Glib::ustring, Glib::ustring>>;
    auto parameters = Parameters::create(std::make_tuple(
        Glib::ustring("org.mpris.MediaPlayer2.Player"),
        Glib::ustring("Metadata")));

    proxy->call("org.freedesktop.DBus.Properties.Get",
        [alive, proxy, name, generation, revision, request]
        (const Glib::RefPtr<Gio::AsyncResult>& result)
    {
        auto self = alive.lock();
        try {
            auto reply = proxy->call_finish(result);
            if (!self || (self->active_player != name) ||
                (self->metadata_refresh_request != request))
            {
                return;
            }

            auto it = self->player_proxies.find(name);
            if ((it == self->player_proxies.end()) ||
                (it->second.generation != generation) ||
                (it->second.metadata_revision != revision))
            {
                return;
            }

            if (!g_variant_is_of_type(reply.gobj(), G_VARIANT_TYPE("(v)")))
            {
                return;
            }

            VariantPtr wrapped(g_variant_get_child_value(reply.gobj(), 0),
                g_variant_unref);
            VariantPtr metadata(g_variant_get_variant(wrapped.get()),
                g_variant_unref);
            if (!g_variant_is_of_type(metadata.get(), G_VARIANT_TYPE_VARDICT))
            {
                return;
            }

            VariantPtr cached(g_dbus_proxy_get_cached_property(
                proxy->gobj(), "Metadata"), g_variant_unref);

            // Do not replace newer signal-driven metadata with an old reply.
            // Updating the proxy cache does not emit PropertiesChanged.
            if (!cached || !g_variant_equal(cached.get(), metadata.get()))
            {
                g_dbus_proxy_set_cached_property(proxy->gobj(), "Metadata",
                    metadata.get());
                self->refresh_media(true, name);
            }

            // The URI may have been valid before the image file was ready.
            if ((self->active_player == name) && !self->state.artwork &&
                !self->current_art_url.empty())
            {
                self->update_album_art(self->current_art_url, true);
                if (self->state.artwork)
                {
                    self->changed.emit();
                }
            }
        } catch (const Glib::Error& error)
        {
            if (self && (self->metadata_refresh_request == request))
            {
                g_debug("Media: metadata refresh failed: %s", error.what());
            }
        }
    }, nullptr, parameters, 3000);
}

std::int64_t MprisBackend::current_position() const
{
    if (position_us < 0)
    {
        return -1;
    }

    auto position = position_us;

    if (playing)
    {
        const auto elapsed =
            g_get_monotonic_time() - position_timestamp;

        position += static_cast<std::int64_t>(
            elapsed * playback_rate);
    }

    position = std::max<std::int64_t>(0, position);

    if (duration_us >= 0)
    {
        position = std::min(position, duration_us);
    }

    return position;
}

void MprisBackend::update_position_text(bool notify)
{
    std::string text =
        format_time(current_position()) +
        " | " +
        format_time(duration_us);

    if (stopped)
    {
        text += " STOPPED";
    } else if (!playing)
    {
        text += " PAUSED";
    }

    if (text != state.position)
    {
        state.position = text;
        if (notify)
        {
            changed.emit();
        }
    }
}

void MprisBackend::update_position_timer()
{
    if (!playing)
    {
        position_timer.disconnect();
        return;
    }

    if (!position_timer.connected())
    {
        position_timer =
            Glib::signal_timeout().connect_seconds(
                [this, alive = weak_from_this()] ()
        {
            auto self = alive.lock();
            if (!self)
            {
                return false;
            }

            update_position_text();
            return true;
        }, 1);
    }
}

void MprisBackend::sync_position()
{
    auto it = player_proxies.find(active_player);

    if ((it == player_proxies.end()) || !it->second.proxy)
    {
        return;
    }

    auto proxy = it->second.proxy;

    const auto request = ++position_request;

    auto alive = weak_from_this();

    using Parameters =
        Glib::Variant<std::tuple<Glib::ustring, Glib::ustring>>;

    auto parameters = Parameters::create(
        std::make_tuple(
            Glib::ustring("org.mpris.MediaPlayer2.Player"),
            Glib::ustring("Position")));

    proxy->call(
        "org.freedesktop.DBus.Properties.Get",
        [this, alive, proxy, request]
        (const Glib::RefPtr<Gio::AsyncResult>& result)
    {
        auto self = alive.lock();
        try {
            auto reply = proxy->call_finish(result);

            if (!self ||
                (request != position_request))
            {
                return;
            }

            VariantPtr wrapped(
                g_variant_get_child_value(reply.gobj(), 0),
                g_variant_unref);

            if (!g_variant_is_of_type(
                wrapped.get(), G_VARIANT_TYPE_VARIANT))
            {
                return;
            }

            VariantPtr value(
                g_variant_get_variant(wrapped.get()),
                g_variant_unref);

            if (g_variant_is_of_type(
                value.get(), G_VARIANT_TYPE_INT64))
            {
                position_us = g_variant_get_int64(value.get());
                position_timestamp = g_get_monotonic_time();

                update_position_text();
            }
        } catch (const Glib::Error& error)
        {
            if (self &&
                (request == position_request))
            {
                g_warning("Media: position request failed: %s",
                    error.what());
            }
        }
    }, nullptr, parameters, 3000);
}

void MprisBackend::update_album_art(
    const std::string& url, bool force)
{
    if (!force && (url == current_art_url))
    {
        return;
    }

    current_art_url = url;

    // Remove any artwork from the previous track.
    state.artwork.reset();

    if (url.empty())
    {
        return;
    }

    // Some players expose embedded artwork as a Base64 data URI.
    if (url.rfind("data:image/", 0) == 0)
    {
        const auto separator = url.find(',');
        if ((separator == std::string::npos) || (separator < 19) ||
            (url.compare(separator - 7, 7, ";base64") != 0))
        {
            return;
        }

        const auto payload_size = url.size() - separator - 1;
        // Limit the encoded payload to avoid excessive allocations.
        constexpr std::size_t max_payload_size = 16 * 1024 * 1024;
        if (!payload_size || (payload_size > max_payload_size))
        {
            return;
        }

        gsize length = 0;
        std::unique_ptr<guchar, decltype(& g_free)> data(
            g_base64_decode(url.c_str() + separator + 1, &length),
            g_free);

        if (!data || !length)
        {
            return;
        }

        // The decoded data remains alive until the stream is destroyed.
        std::unique_ptr<GInputStream, decltype(& g_object_unref)> stream(
            g_memory_input_stream_new_from_data(data.get(), length, nullptr),
            g_object_unref);

        GError *error = nullptr;
        auto pixbuf   = gdk_pixbuf_new_from_stream_at_scale(
            stream.get(), state.icon_size, state.icon_size, TRUE,
            nullptr, &error);

        if (!pixbuf)
        {
            g_warning("Media: failed to decode album artwork: %s",
                error ? error->message : "unknown error");
            g_clear_error(&error);
            return;
        }

        state.artwork = Gdk::Texture::create_for_pixbuf(Glib::wrap(pixbuf));
        return;
    }

    // Otherwise, support local artwork files only.
    if (url.rfind("file://", 0) != 0)
    {
        return;
    }

    std::unique_ptr<gchar, decltype(& g_free)> hostname(
        nullptr, g_free);

    gchar *host = nullptr;

    std::unique_ptr<gchar, decltype(& g_free)> filename(
        g_filename_from_uri(url.c_str(), &host, nullptr),
        g_free);

    hostname.reset(host);

    if (!filename)
    {
        return;
    }

    if (hostname && hostname.get()[0] &&
        (g_ascii_strcasecmp(hostname.get(), "localhost") != 0))
    {
        return;
    }

    try {
        auto pixbuf = Gdk::Pixbuf::create_from_file(
            filename.get(), state.icon_size, state.icon_size, true);

        auto texture = Gdk::Texture::create_for_pixbuf(pixbuf);

        state.artwork = texture;
    } catch (const Glib::Error& error)
    {
        g_warning("Media: failed to load album artwork: %s",
            error.what());
    }
}

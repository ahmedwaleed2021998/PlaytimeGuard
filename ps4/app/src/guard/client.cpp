// Playtime Guard for PS4 - Loopback HTTP/JSON client implementation.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "guard/client.hpp"
#include "third_party/cjson/cJSON.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace pguard
{

namespace
{

const char *json_str(const cJSON *obj, const char *key, const char *fallback = "")
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsString(item) && item->valuestring != nullptr ? item->valuestring : fallback;
}

int json_int(const cJSON *obj, const char *key, int fallback = 0)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(item) ? item->valueint : fallback;
}

bool json_bool(const cJSON *obj, const char *key, bool fallback = false)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsBool(item))
        return cJSON_IsTrue(item);
    return fallback;
}

} // namespace

LoopbackTransport::LoopbackTransport(std::uint16_t port, int timeout_ms)
    : port_(port), timeout_ms_(timeout_ms)
{
}

HttpResponse LoopbackTransport::request(std::string_view method, std::string_view path,
                                        std::string_view body)
{
    HttpResponse res;
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        res.error = "Could not create loopback socket.";
        return res;
    }

    timeval tv{};
    tv.tv_sec = timeout_ms_ / 1000;
    tv.tv_usec = (timeout_ms_ % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#ifdef SO_NOSIGPIPE
    const int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif

    sockaddr_in peer{};
    peer.sin_family = AF_INET;
    peer.sin_port = htons(port_);
    peer.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, reinterpret_cast<const sockaddr *>(&peer), sizeof(peer)) != 0)
    {
        res.error = errno == ECONNREFUSED ? "Background service is not running."
                                          : "Could not connect to background service.";
        close(fd);
        return res;
    }

    std::string raw;
    raw.reserve(256 + body.size());
    raw.append(method);
    raw.push_back(' ');
    raw.append(path);
    raw.append(" HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n");
    if (!body.empty())
    {
        raw.append("Content-Type: application/json\r\nContent-Length: ");
        raw.append(std::to_string(body.size()));
        raw.append("\r\n");
    }
    raw.append("\r\n");
    raw.append(body);

    std::size_t sent = 0;
    while (sent < raw.size())
    {
#ifdef MSG_NOSIGNAL
        const ssize_t n = ::send(fd, raw.data() + sent, raw.size() - sent, MSG_NOSIGNAL);
#else
        const ssize_t n = ::send(fd, raw.data() + sent, raw.size() - sent, 0);
#endif
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
        {
            res.error = "Failed sending request to background service.";
            close(fd);
            return res;
        }
        sent += static_cast<std::size_t>(n);
    }

    std::string reply;
    char buf[4096];
    for (;;)
    {
        const ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        reply.append(buf, static_cast<std::size_t>(n));
        if (reply.size() > 65536)
            break;
    }
    close(fd);

    const std::size_t sep = reply.find("\r\n\r\n");
    if (sep == std::string::npos)
    {
        res.error = "Invalid HTTP response from service.";
        return res;
    }
    const std::size_t line_end = reply.find("\r\n");
    const std::string status_line = reply.substr(0, line_end);
    const std::size_t sp = status_line.find(' ');
    if (sp == std::string::npos)
    {
        res.error = "Invalid HTTP status line.";
        return res;
    }
    res.status = std::atoi(status_line.c_str() + sp + 1);
    res.body = reply.substr(sep + 4);
    return res;
}

ClientResult GuardClient::parse_reply(const HttpResponse &res)
{
    ClientResult out;
    out.http_status = res.status;
    if (res.status == 0)
    {
        out.error = res.error.empty() ? "Background service offline." : res.error;
        return out;
    }

    cJSON *root = cJSON_Parse(res.body.c_str());
    if (!cJSON_IsObject(root))
    {
        cJSON_Delete(root);
        out.error = "Unexpected response from background service.";
        return out;
    }

    if (res.status >= 300)
    {
        out.error = json_str(root, "error", "Action failed.");
        cJSON_Delete(root);
        return out;
    }

    GuardStatus &s = out.status;
    s.online = true;
    s.version = json_str(root, "version");
    s.state = json_str(root, "state", "idle");
    s.mode = json_str(root, "mode", "in_game");
    s.scope = json_str(root, "scope", "session");
    s.limit_seconds = json_int(root, "limitSeconds", 0);
    s.remaining_seconds = json_int(root, "remainingSeconds", 0);
    s.daily_remaining_seconds = json_int(root, "dailyRemainingSeconds", 3600);
    s.used_today_seconds = json_int(root, "usedTodaySeconds", 0);
    s.budget_date = json_str(root, "budgetDate");
    s.default_minutes = json_int(root, "defaultMinutes", 60);
    s.default_mode = json_str(root, "defaultMode", "in_game");
    s.default_scope = json_str(root, "defaultScope", "session");
    s.power_action = json_str(root, "powerAction", "turn_off");
    s.warn_extra = json_bool(root, "warnExtra", true);
    s.close_game = json_bool(root, "closeGame", true);
    s.start_with_system = json_bool(root, "startWithSystem", false);
    s.parental_enabled = json_bool(root, "parentalEnabled", false);
    s.warned_5m = json_bool(root, "warned5m", false);
    s.warned_1m = json_bool(root, "warned1m", false);
    s.warned_15s = json_bool(root, "warned15s", false);
    s.game_running = json_bool(root, "gameRunning", false);
    s.game_active = json_bool(root, "gameActive", false);
    s.game_title_id = json_str(root, "gameTitleId");
    s.shutdown_available = json_bool(root, "shutdownAvailable", false);
    s.rest_available = json_bool(root, "restAvailable", false);
    s.autorun_available = json_bool(root, "autorunAvailable", false);
    s.autorun_enabled = json_bool(root, "autorunEnabled", false);
    s.last_error = json_str(root, "lastError");

    cJSON_Delete(root);
    out.ok = true;
    return out;
}

ClientResult GuardClient::post_json(std::string_view path, void *cjson_obj)
{
    cJSON *obj = static_cast<cJSON *>(cjson_obj);
    char *raw = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    std::string body = raw ? raw : "{}";
    std::free(raw);
    return parse_reply(transport_.request("POST", path, body));
}

ClientResult GuardClient::get_status()
{
    return parse_reply(transport_.request("GET", "/api/status", ""));
}

ClientResult GuardClient::start(int minutes, std::string_view mode, std::string_view scope,
                                std::string_view pin)
{
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(obj, "minutes", minutes);
    cJSON_AddStringToObject(obj, "mode", std::string(mode).c_str());
    cJSON_AddStringToObject(obj, "scope", std::string(scope).c_str());
    if (!pin.empty())
        cJSON_AddStringToObject(obj, "pin", std::string(pin).c_str());
    return post_json("/api/start", obj);
}

ClientResult GuardClient::extend(int minutes, std::string_view pin)
{
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(obj, "minutes", minutes);
    if (!pin.empty())
        cJSON_AddStringToObject(obj, "pin", std::string(pin).c_str());
    return post_json("/api/extend", obj);
}

ClientResult GuardClient::toggle_pause(std::string_view pin)
{
    cJSON *obj = cJSON_CreateObject();
    if (!pin.empty())
        cJSON_AddStringToObject(obj, "pin", std::string(pin).c_str());
    return post_json("/api/pause", obj);
}

ClientResult GuardClient::cancel(std::string_view pin)
{
    cJSON *obj = cJSON_CreateObject();
    if (!pin.empty())
        cJSON_AddStringToObject(obj, "pin", std::string(pin).c_str());
    return post_json("/api/cancel", obj);
}

ClientResult GuardClient::set_defaults(int default_minutes, std::string_view default_mode,
                                     std::string_view default_scope, std::string_view power_action,
                                     bool warn_extra, bool close_game, bool start_with_system,
                                     std::string_view pin)
{
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(obj, "defaultMinutes", default_minutes);
    cJSON_AddStringToObject(obj, "defaultMode", std::string(default_mode).c_str());
    cJSON_AddStringToObject(obj, "defaultScope", std::string(default_scope).c_str());
    cJSON_AddStringToObject(obj, "powerAction", std::string(power_action).c_str());
    cJSON_AddBoolToObject(obj, "warnExtra", warn_extra);
    cJSON_AddBoolToObject(obj, "closeGame", close_game);
    cJSON_AddBoolToObject(obj, "startWithSystem", start_with_system);
    if (!pin.empty())
        cJSON_AddStringToObject(obj, "pin", std::string(pin).c_str());
    return post_json("/api/defaults", obj);
}

ClientResult GuardClient::verify_pin(std::string_view pin)
{
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddStringToObject(obj, "pin", std::string(pin).c_str());
    return post_json("/api/parental/verify", obj);
}

ClientResult GuardClient::enable_parental(std::string_view current_pin, std::string_view new_pin)
{
    cJSON *obj = cJSON_CreateObject();
    if (!current_pin.empty())
        cJSON_AddStringToObject(obj, "pin", std::string(current_pin).c_str());
    cJSON_AddStringToObject(obj, "newPin", std::string(new_pin).c_str());
    return post_json("/api/parental/enable", obj);
}

ClientResult GuardClient::disable_parental(std::string_view pin)
{
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddStringToObject(obj, "pin", std::string(pin).c_str());
    return post_json("/api/parental/disable", obj);
}

ClientResult GuardClient::test_notify()
{
    return parse_reply(transport_.request("POST", "/api/test-notify", "{}"));
}

} // namespace pguard

#pragma once

// Opt-in bindings for a trusted fl::Remote transport. Board is captured by
// value. The caller owns input setup. No method changes pin configuration.
#include "fl/remote/remote.h"

namespace sensor_rpc {

template <typename Board>
bool valid(const Board& board, const fl::json& cfg) {
    if (!cfg.is_object() || cfg.size() != 4) return false;
    const char* fields[] = {"v", "pir", "ir", "intervalMs"};
    for (const auto* field : fields) {
        if (!cfg[field].is_int() || cfg[field].is_bool()) return false;
    }
    const auto pir = cfg["pir"].as_int().value();
    const auto ir = cfg["ir"].as_int().value();
    const auto interval = cfg["intervalMs"].as_int().value();
    return cfg["v"].as_int().value() == 1 && interval >= 50 && interval <= 60000 &&
           pir != ir && pir >= 0 && pir < 64 && ir >= 0 && ir < 64 &&
           board.allowed(static_cast<int>(pir)) && board.allowed(static_cast<int>(ir));
}

template <typename Board>
void bind(fl::Remote& remote, Board board, bool writable = false) {
    remote.bind("sensorRead", [board](const fl::json&) {
        auto result = fl::json::object();
        result.set("device", board.device);
        result.set("uptimeMs", static_cast<fl::i64>(board.uptime()));
        auto levels = fl::json::object();
        for (int gpio = 0; gpio < 64; ++gpio) {
            if (board.allowed(gpio)) levels.set(fl::to_string(gpio), board.level(gpio));
        }
        result.set("levels", levels);
        return result;
    });
    remote.bind("sensorConfigGet", [board](const fl::json&) {
        auto result = fl::json::object();
        result.set("device", board.device);
        fl::string text;
        bool ok = board.load(text);
        fl::json cfg(nullptr);
        if (ok && !text.empty()) {
            cfg = fl::json::parse(text);
            ok = valid(board, cfg);
        }
        if (ok) result.set("settings", cfg);
        result.set("success", ok);
        return result;
    });
    if (!writable) return;
    remote.bind("sensorConfigSave", [board](const fl::json& args) {
        auto result = fl::json::object();
        result.set("device", board.device);
        result.set("success", false);
        const auto body = args.is_array() && args.size() == 1 ? args[0] : args;
        if (!body.is_object() || body.size() != 2 || board.device.empty() ||
            !body["device"].is_string() ||
            body["device"].as_string().value_or("") != board.device) return result;
        const auto cfg = body["settings"];
        if (!valid(board, cfg)) return result;
        fl::string old;
        if (!board.load(old)) return result;
        // Canonical order avoids writes when only the JSON field order changes.
        auto canonical = fl::json::object();
        const char* fields[] = {"v", "pir", "ir", "intervalMs"};
        for (const auto* field : fields) canonical.set(field, cfg[field]);
        if (!valid(board, canonical)) return result;
        const auto text = canonical.to_string();
        if (text.empty() || text.size() >= 128) return result;
        const bool changed = text != old;
        if (changed && !board.save(text)) return result;
        fl::string check;
        if (!board.load(check) || check != text) return result;
        result.set("changed", changed);
        result.set("success", true);
        return result;
    });
}
} // namespace sensor_rpc

#pragma once

#include <future>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

#include "app/tcp_arena.h"
#include "net/arena_assets.h"

namespace nf::solo_arena {

// The window only reads snapshots and takes the connection after setup.
class ArenaOnlineJob {
public:
    ArenaOnlineJob(bool host, nf::TcpEndpoint endpoint, arena_net::Setup setup, uint32_t character,
                   ArenaConnectOptions options, std::shared_ptr<const DiscSource> disc, std::string build)
        : result_(std::async(std::launch::async, [this, host, endpoint, setup = std::move(setup), character,
                     options = std::move(options), disc = std::move(disc), build = std::move(build)]() mutable {
            options.cancelled = &cancelled_;
            options.log = std::make_shared<arena_net::ArenaAttemptLog>(host);
            options.log->stage(arena_net::ConnectStage::GameData);
            options.report = [this](const ArenaLobbyUpdate& update) {
                std::lock_guard lock(mutex_);
                update_ = update;
            };
            if (host) {
                options.start_requested = [this] { return start_.load(); };
                options.take_return_code = [this] {
                    std::lock_guard lock(mutex_);
                    return std::exchange(return_code_, std::nullopt);
                };
            } else options.character_selection = [this]() -> std::optional<uint32_t> {
                if (const auto id = character_.load(); id != UINT32_MAX) return id;
                return std::nullopt;
            };
            arena_net::Compatibility identity{std::move(build), {}};
            try {
                identity.assets = arena_net::fingerprint_assets(*disc);
                if (cancelled()) throw std::runtime_error("Arena connection was cancelled.");
            } catch (const std::exception& error) {
                options.log->failed(error, cancelled());
                throw;
            }
            return std::make_unique<NetworkArena>(ArenaTransportKind::Enet, host, endpoint, setup, identity,
                                                  character, 0, options);
        })) {}

    ~ArenaOnlineJob() { cancel(); }
    void cancel() { cancelled_.store(true); }
    bool cancelled() const { return cancelled_.load(); }
    void start() { start_.store(true); }
    void select_character(uint32_t character) { character_.store(character); }
    void submit_return_code(std::string code) {
        std::lock_guard lock(mutex_);
        return_code_ = std::move(code);
    }
    ArenaLobbyUpdate snapshot() const {
        std::lock_guard lock(mutex_);
        return update_;
    }
    bool complete() const {
        return result_.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }
    std::unique_ptr<NetworkArena> take() { return result_.get(); }

private:
    mutable std::mutex mutex_;
    ArenaLobbyUpdate update_{.status = "Checking Arena game data"};
    std::optional<std::string> return_code_;
    std::atomic<bool> cancelled_{false};
    std::atomic<bool> start_{false};
    std::atomic<uint32_t> character_{UINT32_MAX};
    std::future<std::unique_ptr<NetworkArena>> result_;
};

}  // namespace nf::solo_arena

// A ligação do estilo de menu Modern com o nightfire.exe. Ver ui_modern_app.h.

#include "render/ui_modern_app.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <stdexcept>
#include <thread>
#include <utility>

#include "data/files_bin.h"
#include "data/level_pak.h"
#include "data/plugin_map.h"
#include "data/plugin_weapon_set.h"
#include "data/pack_images.h"
#include "engine/menu_frontend.h"
#include "engine/menu_modern.h"
#include "engine/pc_text.h"
#include "engine/pickup.h"
#include "engine/player_weapon.h"
#include "engine/txt.h"
#include "engine/weapon_wheel.h"
#include "platform/keys.h"
#include "platform/gamepad.h"
#include "platform/os.h"
#include "platform/psi_2d.h"
#include "platform/psi_input.h"
#include "platform/settings.h"
#include "platform/window.h"
#include "render/renderer.h"

namespace nf {

namespace {

std::string read_text(const std::wstring& path, bool* ok) {
    std::string s;
    *ok = false;
    FILE* f = os::open_file(path, "rb");
    if (f == nullptr) return s;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
    std::fclose(f);
    *ok = true;
    return s;
}

// A câmera dos menus do jogo (Menu_CreateSprite).
constexpr uint32_t kMenuCamera = 7;

constexpr const char* kCustomSetSection = "multiplayer";
constexpr std::array<const char*, kPickupSlotsPerSet> kCustomSetKeys{
    "custom_starting", "custom_common", "custom_standard", "custom_specialist", "custom_signature"};

uint32_t pickup_thumbnail_key(int klass) { return 0x80000000u | uint32_t(klass); }

std::wstring arena_label(uint32_t label) {
    if (const std::string* text = plugin_map_text(label)) return ui::widen(*text);
    const char* value = label != 0 ? Txt_BindLabel(label, 0) : nullptr;
    return value != nullptr ? ui::widen(value) : std::wstring{};
}

ui::ArenaSetup::Entry arena_entry(uint32_t id, uint32_t name, uint32_t description, uint32_t image) {
    std::wstring title = arena_label(name);
    if (title.empty()) {
        wchar_t hash[9];
        std::swprintf(hash, std::size(hash), L"%08x", id);
        title = hash;
    }
    return {id, std::move(title), arena_label(description), image};
}

std::vector<ui::ArenaSetup::Entry> character_entries() {
    std::vector<ui::ArenaSetup::Entry> entries;
    for (const auto& row : arena_characters()) {
        auto entry = arena_entry(row.value, row.name_label, row.description_label, row.image);
        entry.skin = row.skin;
        entry.name_label = row.name_label;
        entries.push_back(std::move(entry));
    }
    return entries;
}

}  // namespace

void ModernUiApp::init(Renderer& renderer, const std::wstring& dir, const std::string& build) {
    renderer_ = &renderer;
    tokens_ = ui::default_tokens();
    tokens_status_ = "padrao";
    if (!dir.empty()) {
        bool ok = false;
        const std::string json = read_text(os::join(dir, L"design/tokens.json"), &ok);
        std::string err;
        if (ok) {
            ui::Tokens t = tokens_;
            if (ui::parse_tokens(json, t, &err)) {
                tokens_ = t;
                tokens_status_ = "tokens.json";
            } else {
                tokens_status_ = "tokens.json com erro: " + err;
            }
        }
    }
    pause_.set_tokens(&tokens_);
    pause_.set_build(build);
    fail_.set_tokens(&tokens_);
    fail_.set_build(build);
    results_.set_tokens(&tokens_);
    results_.set_build(build);
    front_.set_tokens(&tokens_);
    front_.set_build(build);
    warning_.set_tokens(&tokens_);
    available_ = renderer.set_modern_ui(dir);
    // Os pedidos das telas entram no tick do gerente de menus do jogo.
    MenuModern_Install();
}

std::optional<uint32_t> ModernUiApp::pick_arena_character(Window& window, const FilesBin& files) {
    if (!available_) throw std::runtime_error("The Arena character picker needs the Modern UI. Use --arena-character to select an ID.");
    auto characters = character_entries();
    std::erase_if(characters, [](const auto& character) { return character.skin == 0; });
    if (characters.empty()) throw std::runtime_error("No Arena characters were found on this disc.");
    std::vector<uint32_t> portraits;
    for (const auto& character : characters) {
        if (character.image != 0) portraits.push_back(character.image);
    }
    if (!portraits.empty() && files.has("07000048.bin")) {
        for (const auto& [hash, texture] : decode_pack_images(files.load("07000048.bin"), portraits)) {
            renderer_->set_ui_image(hash, texture.rgba.data(), texture.width, texture.height);
        }
    }
    for (auto& character : characters) {
        if (renderer_->ui_image(character.image) == nullptr) character.image = 0;
    }
    arena_.open_character_picker(std::move(characters));
    window.set_menu_mode(true);
    window.set_cursor_visible(true);
    const auto& c = tokens_.color.ground;
    const float ground[] = {c.r, c.g, c.b, 1.0f};
    const ui::Measure measure = [&](const std::wstring& t, const ui::TextStyle& s) { return renderer_->modern_measure(t, s); };
    auto previous = std::chrono::steady_clock::now();
    while (arena_.active() && window.pump()) {
        if (window.resized()) renderer_->resize(window.width(), window.height());
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::min(0.1f, std::chrono::duration<float>(now - previous).count());
        previous = now;
        bool keys[256]{};
        if (window.focused()) {
            for (int i = 0; i < 256; ++i) keys[i] = window.key_down(i);
        }
        ui::UiInput input;
        input.keys = keys;
        input.mouse_inside = window.cursor_position(&input.mouse_x, &input.mouse_y);
        input.lmb = keys[key::LButton];
        input.back_button = keys[key::RButton];
        input.wheel = window.take_wheel();
        PadState pads[kMaxPads]{};
        pad_source().poll(pads);
        for (const auto& pad : pads) {
            if (window.focused() && pad.connected) {
                input.pad = &pad;
                if (pad.buttons || std::abs(pad.ly) > 12000) input.device = 1;
                break;
            }
        }
        const ui::Canvas canvas = ui::make_canvas(renderer_->width(), renderer_->height());
        arena_.frame(dt, input, canvas, tokens_);
        if (!arena_.active()) break;
        const ui::Frame frame{tokens_, canvas, measure};
        renderer_->clear_target(ground);
        ui::ImageList art;
        arena_.images(art, frame);
        for (auto& image : art) image.port = true;
        draw_images(art, canvas, FrameParams{});
        ui::DrawList draw;
        arena_.draw(draw, frame);
        renderer_->draw_modern(draw, canvas);
        renderer_->present();
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    window.set_menu_mode(false);
    return arena_.character_choice();
}

bool ModernUiApp::open(ui::Cat cat) {
    if (!available_) return false;
    last_ = cat;
    const MmSnapshot s = MenuModern_Snapshot();
    if (pause_.active() && !pause_.closing()) {
        pause_.show_tab(ui::PauseScreen::Tab::Options, cat);
        return true;
    }
    if (s.screen != MmScreen::Pause) return false;
    pause_.open(s, ui::PauseScreen::Tab::Options, cat);
    return true;
}

bool ModernUiApp::open_last() { return open(last_); }

bool ModernUiApp::open_pause(ui::PauseScreen::Tab tab) {
    if (!available_) return false;
    const MmSnapshot s = MenuModern_Snapshot();
    if (pause_.active() && !pause_.closing()) {
        pause_.show_tab(tab, last_);
        return true;
    }
    if (s.screen != MmScreen::Pause) return false;
    pause_.open(s, tab, last_);
    return true;
}

void ModernUiApp::set_arena_entries(std::vector<ArenaMenuEntry> entries, const FilesBin* weapon_preview_files,
                                    Settings* arena_settings) {
    arena_entries_ = std::move(entries);
    if (available_) {
        for (const PluginMap& map : plugin_maps()) {
            if (map.preview.rgba.empty()) continue;
            renderer_->set_ui_image(plugin_map_image(map.level), map.preview.rgba.data(), map.preview.width, map.preview.height);
        }
    }
    Menu_PortSetArenaPicker(available_ && !arena_entries_.empty());
    arena_pickup_counts_.clear();
    weapon_set_preview_ = available_ && weapon_preview_files != nullptr;
    if (!weapon_set_preview_) return;

    arena_settings_ = arena_settings;
    CustomWeaponSet saved{};
    if (arena_settings_ != nullptr) {
        for (int slot = 0; slot < kPickupSlotsPerSet; ++slot) {
            const int id = arena_settings_->get_int(kCustomSetSection, kCustomSetKeys[slot], 0);
            if (id > 0 && id < kWeaponSlots) saved[slot] = int16_t(id);
        }
    }
    custom_weapon_set_ = Pickup_ValidateCustomSet(saved);

    std::map<int, uint32_t> missing_images;
    for (int klass = 1; klass < kWeaponSlots; ++klass) {
        if (!Pickup_CanCustomizeWeapon(klass, 1) || renderer_->ui_image(weapon_wheel_icon(klass)) != nullptr) continue;
        missing_images.emplace(klass, weapon_def(klass)->pickup_model);
    }

    for (const ArenaMenuEntry& arena : arena_entries_) {
        char filename[13];
        std::snprintf(filename, sizeof(filename), "%08x.bin", arena.level);
        try {
            const Bytes pack = weapon_preview_files->load(filename);
            const auto items = parse_pak(pack);
            const auto main = std::find_if(items.begin(), items.end(), [](const PakItem& item) {
                return item.type == ItemType::MapMain;
            });
            if (main == items.end()) continue;
            const ByteView map = main->view(pack);
            ui::ArenaSetup::PickupCounts counts{};
            for (const Placement& placement : read_placements(map, read_blocks(map))) {
                if ((placement.flags & 0xa0ff) != 0xf0 || uint16_t(placement.params[1]) == 0xffff) continue;
                const unsigned slot = uint16_t(placement.params[0]) - kPickupSetFirst;
                if (slot < counts.size()) ++counts[slot];
            }
            arena_pickup_counts_.emplace(arena.level, counts);
            for (auto icon = missing_images.begin(); icon != missing_images.end();) {
                const Texture texture = decode_pickup_thumbnail(pack, icon->second);
                if (texture.rgba.empty()) {
                    ++icon;
                    continue;
                }
                renderer_->set_ui_image(pickup_thumbnail_key(icon->first), texture.rgba.data(), texture.width, texture.height);
                icon = missing_images.erase(icon);
            }
        } catch (const std::runtime_error&) {
            // Leave the pickup counts unavailable if the disc cannot be read.
        }
    }
}

solo_arena::Launch ModernUiApp::take_arena() { return std::exchange(chosen_arena_, {}); }

ArenaOnlineRequest ModernUiApp::take_online_request() { return std::exchange(online_request_, {}); }

void ModernUiApp::update_arena_online(std::string status, std::string invitation, std::string same_computer_invitation,
                                      int connected, int expected, bool ready, const solo_arena::Launch& preview) {
    if (arena_online_.page() != ui::ArenaOnline::Page::Hosting && arena_online_.page() != ui::ArenaOnline::Page::Joining) return;
    std::wstring details;
    if (expected) details = std::to_wstring(connected) + L" / " + std::to_wstring(expected) + L" players";
    const auto map = std::ranges::find(arena_entries_, preview.level, &ArenaMenuEntry::level);
    if (map != arena_entries_.end()) details += L"  ·  " + arena_label(map->name_label);
    const auto& scenarios = arena_scenarios();
    const auto mode = std::ranges::find(scenarios, preview.rules.scenario, &ArenaMenuChoice::value);
    if (preview.level != 0 && mode != scenarios.end()) details += L"  ·  " + arena_label(mode->name_label);
    if (preview.level != 0) {
        for (const int slot : solo_arena::kNetworkHumanSlots) {
            const auto& player = preview.rules.roster[slot];
            if (player.enabled && player.name_label) details += L"  ·  " + arena_label(player.name_label);
        }
    }
    arena_online_.update(std::move(status), std::move(invitation), std::move(same_computer_invitation),
                         std::move(details), ready);
}

bool ModernUiApp::choose_arena_online_character() {
    auto characters = character_entries();
    std::erase_if(characters, [](const auto& character) { return character.skin == 0; });
    if (characters.empty()) return false;
    online_character_ = true;
    arena_.open_character_picker(std::move(characters));
    arena_online_.show(ui::ArenaOnline::Page::Closed);
    return true;
}

void ModernUiApp::finish_arena_online(std::string error) {
    if (online_character_) {
        online_character_ = false;
        arena_.close();
    }
    if (!error.empty()) {
        arena_online_.show(ui::ArenaOnline::Page::Error);
        arena_online_.update(std::move(error), {}, {}, {}, false);
        return;
    }
    arena_online_.show(ui::ArenaOnline::Page::Closed);
    Menu_PortCloseArenaPicker();
    front_.release_input();
}

ui::ArenaResults::Action ModernUiApp::take_arena_result_action() {
    return std::exchange(arena_result_action_, ui::ArenaResults::Action::None);
}

void ModernUiApp::open_arena_leave() { arena_leave_requested_ = true; }

ModernUiApp::Leave ModernUiApp::take_arena_leave() { return std::exchange(arena_leave_choice_, Leave::None); }

void ModernUiApp::open_arena_lobby() {
    close_arena_lobby();
    arena_lobby_ = true;
}

void ModernUiApp::close_arena_lobby() {
    if (!arena_lobby_) return;
    arena_lobby_ = lobby_claimed_ = lobby_setup_ = lobby_character_ = online_setup_ = open_arena_setup_ = false;
    lobby_view_ = {};
    online_request_ = {};
    arena_.close();
    finish_arena_online();
}

void ModernUiApp::update_arena_lobby(ArenaLobbyView view) {
    lobby_view_ = std::move(view);
    // Someone else was faster, or the match starts without waiting for this screen.
    if (!lobby_view_.is_owner && !lobby_view_.can_set_up) lobby_claimed_ = false;
    if (lobby_setup_ && !lobby_view_.is_owner) arena_.close();
    if (lobby_character_ && lobby_view_.starting) arena_.close();
    if (arena_online_.page() != ui::ArenaOnline::Page::Lobby) return;
    std::wstring details;
    for (int i = 0; i < int(lobby_view_.present.size()); ++i) {
        if (!lobby_view_.present[i]) continue;
        if (!details.empty()) details += L"  ·  ";
        const auto character = std::ranges::find(arena_characters(), lobby_view_.characters[i], &ArenaMenuChoice::value);
        details += std::to_wstring(i + 1) + L". " +
                   (character != arena_characters().end() ? arena_label(character->name_label) : std::wstring(L"Player"));
        if (i == lobby_view_.local) details += L" (you)";
    }
    arena_online_.update_lobby(lobby_view_.status, std::move(details), lobby_view_.can_set_up && !lobby_claimed_, lobby_view_.starting);
}

bool ModernUiApp::active() const {
    return arena_.active() || arena_online_.active() || arena_results_active() || arena_leave_active() || pause_.active() || fail_.active() ||
           results_.active() || front_.active() || warning_.active();
}

uint32_t ModernUiApp::hidden_2d() const {
    // O fim de missão pela morte deixa o HUD (só a cortina de sangue está nele); as outras telas cobrem todo o 2D do
    // jogo (num fracasso por objetivo o HUD ainda mostra a vida e a munição).
    if (arena_.active() || arena_online_.active() || arena_results_active() || pause_.active() || results_.active() || front_.active() || warning_.active()) return ~0u;
    if (fail_.active()) return fail_.died() ? 1u << kMenuCamera : ~0u;
    return 0;
}

void ModernUiApp::frame(float dt, const ModernUiInput& in, bool enabled, bool arena_results_enabled,
                       ui::ArenaResults::Mode arena_results_mode) {
    const MmSnapshot s = MenuModern_Snapshot();
    // As telas seguem o menu aberto do jogo.
    const auto follow = [&](auto& screen, MmScreen which, auto open) {
        const bool live = screen.active() && !screen.closing();
        if (s.screen == which) {
            if (!live && enabled && available_) open();
        } else if (live) {
            screen.close();
            MenuModern_Clear();
        }
    };
    follow(pause_, MmScreen::Pause, [&] { pause_.open(s, ui::PauseScreen::Tab::Pause, last_); });
    follow(fail_, MmScreen::Fail, [&] { fail_.open(s); });
    follow(results_, MmScreen::Results, [&] { results_.open(s); });
    // O menu principal: a arte do título existe no pacote (sem ela, a marca Modern); o fundo em laço de uma página, se
    // toca, no lugar dela.
    front_.set_art(psi_2d_texture_slot(0x3000074) >= 0);
    front_.set_movie(movie_ && movie_loop_ && renderer_->movie_image() != nullptr);
    follow(front_, MmScreen::Front, [&] { front_.open(s); });
    if (arena_end_notice_ && s.page == kMmFeMain && front_.active() && !front_.closing()) {
        front_.notify(ui::widen(PcText_Utf8(*arena_end_notice_)));
        arena_end_notice_.reset();
    }
    // O aviso de controle desconectado: só desenho, o jogo cuida da volta (a fila não muda).
    if (s.screen == MmScreen::Warning) {
        if (!(warning_.active() && !warning_.closing()) && enabled && available_) warning_.open(s);
    } else if (warning_.active() && !warning_.closing()) {
        warning_.close();
    }
    arena_results_.follow(available_ && arena_results_enabled && s.screen == MmScreen::None && solo_arena::finished()
                              ? &solo_arena::round() : nullptr, arena_results_mode);
    const bool open_arena_leave = std::exchange(arena_leave_requested_, false);
    if (arena_results_mode == ui::ArenaResults::Mode::Solo || solo_arena::finished()) arena_leave_ = {};
    const bool resume_arena = arena_setup_resume_.level != 0 && s.page == kMmFeMain;
    if (Menu_PortTakeArenaPickerRequest()) arena_online_.show(ui::ArenaOnline::Page::Entry);
    if (arena_lobby_ && s.page == kMmFeMain && front_.active() && !front_.closing() && !arena_online_.active() && !arena_.active()) {
        lobby_setup_ = lobby_character_ = online_setup_ = false;  // closed by update_arena_lobby()
        Menu_PortOpenArenaPicker();
        arena_online_.show(ui::ArenaOnline::Page::Lobby);
    }
    if (arena_lobby_active() && lobby_view_.is_owner && std::exchange(lobby_claimed_, false)) {
        arena_setup_resume_ = lobby_view_.last;
        lobby_setup_ = online_setup_ = open_arena_setup_ = true;
        arena_online_.show(ui::ArenaOnline::Page::Closed);
    }
    if (std::exchange(open_arena_setup_, false) || resume_arena) {
        if (resume_arena && !lobby_setup_) online_setup_ = false;
        std::vector<ui::ArenaSetup::Entry> maps, scenarios;
        for (const auto& row : arena_entries_) {
            auto arena = arena_entry(row.level, row.name_label, row.description_label, row.image);
            if (const auto counts = arena_pickup_counts_.find(row.level); counts != arena_pickup_counts_.end()) {
                arena.pickup_counts = counts->second;
            }
            if (const PluginMap* map = find_plugin_map(row.level)) arena.bots = map->bots;
            maps.push_back(std::move(arena));
        }
        for (const auto& row : arena_scenarios()) {
            scenarios.push_back(arena_entry(row.value, row.name_label, row.description_label, row.image));
        }
        // P_MPPLAYERMODS_Handler: rótulos em ordem de linhas da PickupMatrix.
        constexpr std::array<uint32_t, kPickupSets> names{0x1a0, 0x1a2, 0x1a4, 0x1a6, 0x1a8, 0x24f,
                                                         0x3db, 0x3dc, 0x3dd, 0x3de, 0x1b2};
        constexpr std::array<uint32_t, kPickupSets> descriptions{0x1a1, 0x1a3, 0x1a5, 0x1a7, 0x1a9, 0x250,
                                                                0, 0, 0, 0, 0x1000327};
        std::vector<ui::ArenaSetup::Entry> weapon_sets;
        for (uint32_t i = 0; i < names.size(); ++i) weapon_sets.push_back(arena_entry(i, names[i], descriptions[i], 0));
        for (const PluginWeaponSet& set : plugin_weapon_sets()) {
            ui::ArenaSetup::Entry entry{uint32_t(kCustomPickupSet + 1), ui::widen(set.plugin.name), ui::widen(set.plugin.description)};
            entry.weapons = Pickup_ValidateCustomSet(set.weapons);
            weapon_sets.push_back(std::move(entry));
        }
        ui::ArenaSetup::WeaponPreview preview{};
        if (weapon_set_preview_) {
            preview.sets.resize(weapon_sets.size() + 1);
            preview.saved = custom_weapon_set_;
            const auto weapon_entry = [&](int klass) -> ui::ArenaSetup::Weapon {
                uint32_t image = weapon_wheel_icon(klass);
                if (renderer_->ui_image(image) == nullptr) image = pickup_thumbnail_key(klass);
                if (renderer_->ui_image(image) == nullptr) image = 0;
                return {arena_label(weapon_def(klass)->name_label), image, int16_t(klass), Pickup_CanCustomizeWeapon(klass, 0)};
            };
            for (int set = 0; set < kRandomPickupSet; ++set) {
                for (int slot = 0; slot < kPickupSlotsPerSet; ++slot) {
                    const int item = Pickup_WeaponForSet(set, slot);
                    if (item == 0) continue;
                    const int klass = weapon_def(item)->klass;
                    if (klass > 0 && klass < kWeaponSlots) preview.sets[set][slot] = weapon_entry(klass);
                }
            }
            for (size_t set = 0; set < weapon_sets.size(); ++set) {
                if (!weapon_sets[set].weapons) continue;
                for (int slot = 0; slot < kPickupSlotsPerSet; ++slot) preview.sets[set][slot] = weapon_entry((*weapon_sets[set].weapons)[slot]);
            }
            for (int klass = 1; klass < kWeaponSlots; ++klass) {
                if (!Pickup_CanCustomizeWeapon(klass, 1)) continue;
                auto weapon = weapon_entry(klass);
                // The two SG5 models share a HUD name. Label the Cloak and Dagger variant using its preset.
                if (klass == 0x16) weapon.name += L" (" + arena_label(names[9]) + L")";
                if (!weapon.name.empty()) preview.catalog.push_back(std::move(weapon));
            }
            std::sort(preview.catalog.begin(), preview.catalog.end(), [](const auto& left, const auto& right) {
                return left.name < right.name;
            });
            weapon_sets.push_back({kCustomPickupSet, ui::widen(PcText_Utf8(PcText::ArenaCustomWeaponSet, PcText_Language())), {}});
        }
        // P_MPENVIROMODS_Handler: Near, Far, Random.
        ui::ArenaSetup::RespawnChoices respawn_choices{
            arena_entry(0, 0x1b0, 0x100002f, 0), arena_entry(1, 0x1b1, 0x1000030, 0),
            arena_entry(2, 0x1b2, 0x1000031, 0),
        };
        arena_.open(std::move(maps), std::move(scenarios), character_entries(), std::move(weapon_sets),
                    std::move(respawn_choices), std::exchange(arena_setup_resume_, {}), std::move(preview), online_setup_, lobby_setup_);
        if (!arena_.active()) Menu_PortCloseArenaPicker();
    }
    if (!active() && !open_arena_leave) {
        if (was_active_) {
            psiInput_SetModal(false);
            was_active_ = false;
        }
        return;
    }
    ui::UiInput ui_in;
    ui_in.keys = in.keys;
    ui_in.mouse_inside = in.mouse_inside;
    ui_in.mouse_x = in.mouse_x;
    ui_in.mouse_y = in.mouse_y;
    const bool* k = in.keys;
    ui_in.lmb = k != nullptr && k[nf::key::LButton];
    ui_in.back_button = k != nullptr && (k[nf::key::RButton] || k[nf::key::XButton1]);
    ui_in.wheel = in.wheel;
    ui_in.pad = psiInput_PlayerPad();
    ui_in.device = psiInput_ActiveDevice();
    const ui::Canvas cv = ui::make_canvas(renderer_->width(), renderer_->height());
    if (open_arena_leave || arena_leave_active()) {
        const ui::Frame frame{tokens_, cv, [this](const std::wstring& text, const ui::TextStyle& style) {
                                  return renderer_->modern_measure(text, style);
                              }};
        if (open_arena_leave) {
            const auto text = [](PcText label) { return ui::widen(PcText_Utf8(label)); };
            arena_leave_.show(text(PcText::ArenaLeaveTitle), text(PcText::ArenaLeaveBody),
                              {text(PcText::ArenaLobby), text(PcText::ArenaDisconnect), text(PcText::MdCancel)}, 2, frame);
            arena_leave_nav_.reset();
        }
        auto& nav = arena_leave_nav_;
        nav.read(ui_in, cv, dt, tokens_, true);
        int focus = arena_leave_.focus;
        if (nav.fire(ui::Nav::Left)) focus = std::max(0, focus - 1);
        if (nav.fire(ui::Nav::Right)) focus = std::min(2, focus + 1);
        const int hit = nav.inside ? arena_leave_.hit(nav.mx, nav.my) : -1;
        if (hit >= 0 && (nav.moved || nav.pressed)) focus = hit;
        if (focus != arena_leave_.focus) {
            arena_leave_.focus = focus;
            const auto& button = arena_leave_.button_rects[size_t(focus)];
            arena_leave_.mark.move_to(button.x0, button.x1, button.y1, frame, true);
        }
        const bool cancel = nav.fire(ui::Nav::Back) || nav.back || nav.fire(ui::Nav::Start);
        if (cancel || nav.fire(ui::Nav::Select) || (hit >= 0 && nav.pressed)) {
            arena_leave_choice_ = cancel || focus == 2 ? Leave::None : focus == 0 ? Leave::Lobby : Leave::Disconnect;
            arena_leave_ = {};
        } else {
            arena_leave_.update(dt);
        }
        psiInput_SetModal(true);
        was_active_ = true;
        return;
    }
    if (arena_results_active()) {
        arena_result_action_ = arena_results_.frame(dt, ui_in, cv, tokens_);
        psiInput_SetModal(true);
        was_active_ = true;
        return;
    }
    if (arena_online_.active()) {
        using Action = ui::ArenaOnline::Action;
        using Page = ui::ArenaOnline::Page;
        switch (const auto action = arena_online_.frame(dt, ui_in, cv, tokens_)) {
            case Action::Local:
            case Action::Host:
                online_setup_ = action == Action::Host;
                open_arena_setup_ = true;
                arena_online_.show(Page::Closed);
                break;
            case Action::Join:
                arena_online_.show(Page::Join);
                break;
            case Action::Connect:
                online_request_ = {.action = Action::Join, .code = arena_online_.code()};
                arena_online_.show(Page::Joining);
                break;
            case Action::Back:
                if (arena_online_.page() == Page::Entry) finish_arena_online();
                else arena_online_.show(Page::Entry);
                break;
            case Action::Cancel:
                online_request_ = {.action = action};
                arena_online_.show(Page::Entry);
                break;
            case Action::Copy:
                online_request_ = {.action = Action::Copy, .code = arena_online_.invitation()};
                break;
            case Action::CopySameComputer:
                online_request_ = {.action = Action::Copy, .code = arena_online_.same_computer_invitation()};
                break;
            case Action::CopyReturn:
                online_request_ = {.action = Action::Copy, .code = arena_online_.return_code()};
                break;
            case Action::Paste:
            case Action::PasteReturn:
            case Action::Start:
                online_request_ = {.action = action};
                break;
            case Action::NextMatch:
                lobby_claimed_ = true;
                online_request_ = {.action = action};
                break;
            case Action::ChangeCharacter: {
                auto characters = character_entries();
                std::erase_if(characters, [](const auto& character) { return character.skin == 0; });
                if (characters.empty()) break;
                lobby_character_ = true;
                arena_.open_character_picker(std::move(characters));
                arena_online_.show(Page::Closed);
                break;
            }
            case Action::Disconnect:
                online_request_ = {.action = action};
                break;
            case Action::Character:
            case Action::Propose:
            case Action::GiveUp:
            case Action::None:
                break;
        }
        psiInput_SetModal(true);
        was_active_ = true;
        return;
    }
    if (arena_.active()) {
        if (s.page != kMmFeMain) arena_.close();
        else chosen_arena_ = arena_.frame(dt, ui_in, cv, tokens_);
        if (const auto saved = arena_.take_custom_set()) {
            custom_weapon_set_ = *saved;
            if (arena_settings_ != nullptr) {
                for (int slot = 0; slot < kPickupSlotsPerSet; ++slot) {
                    arena_settings_->set_int(kCustomSetSection, kCustomSetKeys[slot], (*saved)[slot]);
                }
                if (!arena_settings_->save()) std::fprintf(stderr, "Could not save the custom weapon set.\n");
            }
        }
        if (!arena_.active()) {
            using Page = ui::ArenaOnline::Page;
            using Action = ui::ArenaOnline::Action;
            if (std::exchange(lobby_character_, false)) {
                if (const auto character = arena_.character_choice()) {
                    online_request_ = {.action = Action::Character, .character = *character};
                }
                arena_online_.show(Page::Lobby);
            } else if (std::exchange(lobby_setup_, false)) {
                online_setup_ = false;
                if (chosen_arena_.level != 0) {
                    online_request_ = {.action = Action::Propose, .launch = std::exchange(chosen_arena_, {})};
                } else {
                    online_request_ = {.action = Action::GiveUp};
                }
                arena_online_.show(Page::Lobby);
            } else if (std::exchange(online_character_, false)) {
                if (const auto character = arena_.character_choice()) {
                    online_request_ = {.action = Action::Character, .character = *character};
                    arena_online_.show(Page::Joining);
                } else {
                    online_request_ = {.action = Action::Cancel};
                    arena_online_.show(Page::Entry);
                }
            } else if (chosen_arena_.level != 0 && online_setup_) {
                online_request_ = {.action = Action::Host, .launch = std::exchange(chosen_arena_, {})};
                arena_online_.show(Page::Hosting);
            } else if (chosen_arena_.level != 0 || s.page != kMmFeMain) {
                Menu_PortCloseArenaPicker();
                front_.release_input();
            } else {
                arena_online_.show(Page::Entry);
            }
        }
        psiInput_SetModal(true);
        was_active_ = true;
        return;
    }
    Renderer* r = renderer_;
    const ui::Measure measure = [r](const std::wstring& t, const ui::TextStyle& st) { return r->modern_measure(t, st); };
    pause_.frame(dt, ui_in, s, cv, measure);
    fail_.frame(dt, ui_in, s, cv, measure);
    results_.frame(dt, ui_in, s, cv, measure);
    // Um filme de tela cheia: o menu principal Modern não recebe nada (o jogo recebe: Start pula o filme como na página
    // do jogo, Menu_StopMovie).
    front_.frame(dt, movie_full() ? ui::UiInput{} : ui_in, s, cv, measure);
    warning_.frame(dt, s, cv, measure);
    if (pause_.active() && pause_.tab() == ui::PauseScreen::Tab::Options) last_ = pause_.options().category();
    // O jogo não recebe nada enquanto uma tela está de pé; fechando (o menu do jogo já sumiu), já recebe.
    // O aviso de controle desconectado não prende: o jogo espera o Start dele.
    const bool live = (pause_.active() && !pause_.closing()) || (fail_.active() && !fail_.closing()) ||
                      (results_.active() && !results_.closing()) ||
                      (front_.active() && !front_.closing() && !movie_full());
    if (live != was_active_) {
        psiInput_SetModal(live);
        was_active_ = live;
    }
}

void ModernUiApp::draw_images(const ui::ImageList& list, const ui::Canvas& cv, const FrameParams& frame) {
    DrawItem item;
    item.blend = Blend::Alpha;
    item.clip2d[2] = float(renderer_->width());
    item.clip2d[3] = float(renderer_->height());
    for (const ui::ImageCmd& c : list) {
        int tw = 0, th = 0;
        // O quadro do filme que toca (a textura do renderizador, não uma do jogo), ou uma imagem do port.
        GpuImage* movie = c.hash == ui::kMovieImage ? renderer_->movie_image() : nullptr;
        const bool port = c.port || is_plugin_map_image(c.hash);
        if (port) movie = renderer_->ui_image(c.hash);
        const int32_t slot = movie != nullptr || port ? -1 : psi_2d_texture_slot(c.hash, &tw, &th);
        if ((slot < 0 && movie == nullptr) || c.alpha <= 0.001f) continue;
        Quad2D q;
        q.image = movie;
        q.smooth = port;
        q.x0 = ui::window_x(cv, c.r.x0);
        q.y0 = ui::window_y(cv, c.r.y0);
        q.x1 = ui::window_x(cv, c.r.x1);
        q.y1 = ui::window_y(cv, c.r.y1);
        q.u0 = c.uv.x0;
        q.v0 = c.uv.y0;
        q.u1 = c.uv.x1;
        q.v1 = c.uv.y1;
        if (c.whole && tw > 0 && th > 0) {
            q.u0 = 0.5f / float(tw);
            q.v0 = 0.5f / float(th);
            q.u1 = 1.0f - q.u0;
            q.v1 = 1.0f - q.v0;
        }
        // A cor na escala do GS (0x80 = 1): a textura como ela é (vezes a cor de tint), com o alfa da imagem.
        q.rgba[0] = uint8_t(std::clamp(c.tint.r, 0.0f, 1.0f) * 128.0f + 0.5f);
        q.rgba[1] = uint8_t(std::clamp(c.tint.g, 0.0f, 1.0f) * 128.0f + 0.5f);
        q.rgba[2] = uint8_t(std::clamp(c.tint.b, 0.0f, 1.0f) * 128.0f + 0.5f);
        q.rgba[3] = uint8_t(std::clamp(c.alpha, 0.0f, 1.0f) * 128.0f + 0.5f);
        q.texture = slot;
        q.alpha = 0x44;
        q.linear = true;
        item.quads2d.push_back(q);
    }
    if (!item.quads2d.empty()) renderer_->render_2d({item}, frame);
}

void ModernUiApp::draw(const std::vector<DrawItem>& overlay, const FrameParams& frame) {
    if (!active() || renderer_ == nullptr) return;
    const ui::Canvas cv = ui::make_canvas(renderer_->width(), renderer_->height());
    Renderer* r = renderer_;
    const ui::Measure measure = [r](const std::wstring& t, const ui::TextStyle& st) { return r->modern_measure(t, st); };
    if (arena_online_.active()) {
        ui::DrawList list;
        arena_online_.draw(list, ui::Frame{tokens_, cv, measure});
        renderer_->draw_modern(list, cv);
        return;
    }
    if (arena_leave_active()) {
        ui::DrawList list;
        arena_leave_.draw(list, ui::Frame{tokens_, cv, measure});
        renderer_->draw_modern(list, cv);
        return;
    }
    if (arena_results_active()) {
        ui::DrawList list;
        arena_results_.draw(list, ui::Frame{tokens_, cv, measure});
        renderer_->draw_modern(list, cv);
        return;
    }
    if (front_.active() && !movie_full()) {
        // O menu principal, em camadas: o fundo, a arte do título (desfocada nos menus; ou o filme de fundo da página),
        // o véu, as imagens do jogo (o logotipo, a imagem da missão) e o resto. Com um filme de tela cheia, só ele (o
        // renderizador já o desenhou como fundo do quadro).
        ui::DrawList back;
        front_.build_back(back, cv, measure);
        renderer_->draw_modern(back, cv);
        ui::ImageList art;
        front_.backdrop(art, cv);
        draw_images(art, cv, frame);
        // O desfoque é de um núcleo fixo em 1/4 da janela: numa janela alta ele passa mais vezes, para a arte ficar tão
        // desfocada em 4K quanto em 1080p (o logotipo dela não aparece atrás das linhas).
        const int passes = std::max(1, int(std::lround(double(renderer_->height()) / 1080.0)));
        for (int i = 0; i < passes; ++i) renderer_->blur_background(front_.blur());
        ui::DrawList veil;
        front_.build_veil(veil, cv, measure);
        renderer_->draw_modern(veil, cv);
        if (!arena_.active()) {
            ui::ImageList pictures;
            front_.images(pictures, cv);
            draw_images(pictures, cv, frame);
            ui::DrawList dl;
            front_.build(dl, cv, measure);
            renderer_->draw_modern(dl, cv);
        }
    }
    if (arena_.active()) {
        const ui::Frame setup_frame{tokens_, cv, measure};
        if (!front_.active()) {
            ui::DrawList background;
            background.fill({cv.left, cv.top, cv.right, cv.bottom}, tokens_.color.ground);
            ui::draw_background(background, setup_frame, 1.0f);
            renderer_->draw_modern(background, cv);
        }
        ui::DrawList backdrop;
        arena_.draw_back(backdrop, setup_frame);
        if (!backdrop.cmds.empty()) renderer_->draw_modern(backdrop, cv);
        ui::ImageList images;
        arena_.images(images, setup_frame);
        draw_images(images, cv, frame);
        ui::DrawList setup;
        arena_.draw(setup, setup_frame);
        renderer_->draw_modern(setup, cv);
        return;
    }
    const float scene_blur = std::max({pause_.background(), fail_.background(), warning_.background()});
    if (scene_blur > 0.0f) renderer_->blur_background(scene_blur);
    // O 2D do jogo que fica (a cortina de sangue do fim de missão): nítido sobre a cena desfocada, embaixo do véu da
    // tela e do texto.
    if (!overlay.empty()) renderer_->render_2d(overlay, frame);
    ui::DrawList back;
    fail_.build_back(back, cv, measure);
    if (!back.cmds.empty()) renderer_->draw_modern(back, cv);
    ui::DrawList dl;
    fail_.build(dl, cv, measure);
    results_.build(dl, cv, measure);
    pause_.build(dl, cv, measure);
    warning_.build(dl, cv, measure);
    renderer_->draw_modern(dl, cv);
}

int ModernUiApp::load_wheel_icons(const FilesBin& files) {
    wheel_icons_ = 0;
    if (renderer_ == nullptr || !files.has("07000048.bin")) return 0;
    uint32_t hashes[96];
    const int n = weapon_wheel_icon_hashes(hashes, 96);
    const std::vector<uint32_t> want(hashes, hashes + n);
    Bytes pak;
    try {
        pak = files.load("07000048.bin");
    } catch (const std::exception&) {
        return 0;
    }
    for (const auto& [hash, tex] : decode_pack_images(pak, want)) {
        const std::vector<uint8_t> icon = ui::wheel_icon_image(tex.rgba.data(), tex.width, tex.height);
        renderer_->set_ui_image(hash, icon.data(), tex.width, tex.height);
        ++wheel_icons_;
    }
    return wheel_icons_;
}

void ModernUiApp::draw_wheel(ui::WheelView view, const FrameParams& frame) {
    if (renderer_ == nullptr || !available_) return;
    // Sem a imagem carregada, o espaço fica com o texto.
    for (auto* ring : {&view.weapons, &view.gadgets}) {
        for (ui::WheelViewSlot& s : *ring) {
            if (s.icon != 0 && renderer_->ui_image(s.icon) == nullptr) s.icon = 0;
        }
    }
    const ui::Canvas cv = ui::make_canvas(renderer_->width(), renderer_->height());
    Renderer* r = renderer_;
    const ui::Measure measure = [r](const std::wstring& t, const ui::TextStyle& st) { return r->modern_measure(t, st); };
    ui::DrawList back, front;
    ui::ImageList icons;
    ui::build_weapon_wheel(back, icons, front, cv, tokens_, measure, view);
    renderer_->draw_modern(back, cv);
    draw_images(icons, cv, frame);
    renderer_->draw_modern(front, cv);
}

bool ModernUiApp::mouse_active() const {
    if (arena_.active() || arena_online_.active() || arena_results_active() || arena_leave_active()) return true;
    if (pause_.active()) return pause_.mouse_active();
    if (fail_.active()) return fail_.mouse_active();
    if (results_.active()) return results_.mouse_active();
    if (front_.active()) return front_.mouse_active();
    return false;
}

std::string ModernUiApp::describe() const {
    std::string s = pause_.options().describe();
    s += " | desenho " + (renderer_ != nullptr ? renderer_->modern_describe() : std::string("-"));
    s += " tokens " + tokens_status_;
    if (arena_.active()) s += "\n" + arena_.describe();
    if (arena_online_.active()) s += "\narena_online page " + std::to_string(int(arena_online_.page()));
    if (arena_results_active()) s += "\narena_results focus " + std::to_string(arena_results_.focus());
    char bridge[256];
    MenuModern_Describe(bridge, sizeof(bridge));
    s += "\n" + pause_.describe() + "\n" + fail_.describe() + "\n" + results_.describe() + "\n" + front_.describe() + "\n" +
         warning_.describe() + "\nponte_moderna " + bridge;
    return s;
}

}  // namespace nf

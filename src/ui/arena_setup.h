#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "engine/solo_arena.h"
#include "ui/modern_input.h"

namespace nf::ui {

class ArenaSetup {
public:
    using PickupCounts = std::array<int, kPickupSlotsPerSet>;

    struct Entry {
        uint32_t id;
        std::wstring title;
        std::wstring description;
        uint32_t image = 0;
        uint32_t skin = 0;
        uint32_t name_label = 0;
        std::optional<PickupCounts> pickup_counts{};
        std::optional<CustomWeaponSet> weapons{};  // a plugin's weapon set: a match plays it as a custom set
        bool bots = true;  // maps: false without bot navigation. Ravine never has it
    };

    struct Weapon {
        std::wstring name;
        uint32_t image = 0;
        int16_t id = 0;
        bool starting_weapon = false;
    };
    using WeaponSet = std::array<Weapon, kPickupSlotsPerSet>;

    struct WeaponPreview {
        std::vector<WeaponSet> sets;
        std::vector<Weapon> catalog;
        CustomWeaponSet saved;
    };

    enum class Page { Players, Map, Scenario, Team, Character, Handicap, Options, Bots, BotCharacter, BotSettings,
                      Rules, PlayerMods, Environment, WeaponSets, WeaponCatalog, SpecialFeatures };

    using RespawnChoices = std::array<Entry, solo_arena::kSpawnModeCount>;

    void open(std::vector<Entry> maps, std::vector<Entry> scenarios, std::vector<Entry> characters,
              std::vector<Entry> weapon_sets, RespawnChoices respawn_choices, solo_arena::Launch resume = {},
              WeaponPreview preview = {}, bool online = false, bool connected = false);
    void open_character_picker(std::vector<Entry> characters);
    std::optional<uint32_t> character_choice() const { return character_choice_; }
    void close() { open_ = false; }
    bool active() const { return open_; }
    Page page() const { return page_; }
    solo_arena::Launch frame(float dt, const UiInput& in, const Canvas& canvas, const Tokens& tokens);
    void draw_back(DrawList& list, const Frame& frame) const;
    void draw(DrawList& list, const Frame& frame) const;
    void images(ImageList& list, const Frame& frame) const;
    std::string describe() const;
    std::optional<CustomWeaponSet> take_custom_set();

private:
    enum class Action { Locked, Next, ChangeMap, ChangeScenario, Map, Scenario, PlayerTeam, Character, Bots, BotSlot, BotCharacter, RandomizeBots,
                        Rules, PlayerMods,
                        Environment, SpecialFeatures, Start, BrowseWeaponSets, PlayerHealth, BotEnabled, BotHealth, BotTeam, BotMoveSpeed, BotPersonality, BotAggression, BotAccuracy,
                        BotReaction, BotRecovery, ScoreLimit, Duration, Lives, FriendlyFire, Professional,
                        LocationDamage, TeamId, WeaponSet, Respawn, FixedGuns, ExplosiveScenery, Grapple, MiniVehicles,
                        WobblyPelican, DizzyWalrus, FuzzyTeapot, SleepyCactus, JollyPickle };
    struct Row {
        std::wstring label;
        Action action;
        std::wstring value{};
        std::wstring description{};
        uint32_t image = 0;
        uint32_t id = 0;
    };
    struct Location {
        Page page;
        int focus;
    };

    static bool map_has_bots(const Entry& map);
    bool bots_available() const;  // on the selected map
    std::vector<Row> rows() const;
    Rect row_rect(const Tokens& tokens, int index) const;
    Rect back_rect(const Tokens& tokens) const;
    Rect image_rect(const Tokens& tokens) const;
    void draw_weapon_sets(DrawList& list, const Frame& frame) const;
    void draw_weapon_catalog(DrawList& list, const Frame& frame) const;
    void frame_weapon_sets(const Tokens& tokens, bool click);
    void frame_weapon_catalog(bool click);
    void edit_weapon_slot(int slot);
    const Weapon& preview_weapon(int slot) const;
    bool custom_preview() const;
    void align_scroll();
    void show(Page page, int focus);
    void go(Page page, int focus = 0);
    void back();
    solo_arena::Launch choose(const Row& row);
    solo_arena::Launch quick_game();
    bool changing() const;
    void set_scenario(uint32_t scenario);
    int find_weapon_set(const solo_arena::Rules& rules) const;
    void set_weapon_set(int index);
    void randomize_bots();
    static bool adjustable(Action action);
    void adjust(Action action, int direction);
    const Entry* selected_map() const;
    const Entry& bot_character(const solo_arena::ParticipantConfig& settings) const;

    std::vector<Entry> maps_, scenarios_, characters_, weapon_sets_;
    bool character_picker_ = false;
    bool online_ = false;
    bool connected_ = false;  // the players are already here, so the setup starts at the last match's options
    std::optional<uint32_t> character_choice_;
    RespawnChoices respawn_choices_{};
    WeaponPreview weapon_preview_;
    CustomWeaponSet draft_weapons_{};
    std::optional<CustomWeaponSet> confirmed_weapons_;
    std::vector<const Weapon*> catalog_choices_;
    std::vector<Location> history_;
    NavState nav_;
    Page page_ = Page::Players;
    int focus_ = 0;
    int first_ = 0;
    int bot_slot_ = 0;
    int weapon_set_ = 0;  // in weapon_sets_; the rules hold the set's number
    int preview_weapon_set_ = 0;
    int catalog_slot_ = 0;
    bool open_ = false;
    solo_arena::Launch setup_{};
};

}  // namespace nf::ui

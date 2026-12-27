# Solo Arena multiplayer

## Multiplayer setup

From the main menu, select **Multiplayer → Local Match**, confirm **1 player**, pick a map, select a scenario and choose a character. In the team scenarios, select **MI6** or **Phoenix** before choosing your character. Set your health handicap and select **Continue** to open **Match options**.

Skyrail, Fort Knox, Snow Blind, Phoenix Base, Atlantis, Missile Silo, and Sub Pen support up to four bots. Maps from [plugins](plugins.md) join the list, and online every player needs the same version of the plugin. Ravine opens for solo exploration because the disc has no bot navigation graph for that map. Online, two to four players can play it without bots or mini-vehicles, and the host can change **Game rules**. A plugin map without bot navigation also has no bots: alone it opens for exploration, and online it keeps every mode and mini-vehicles. To explore any other map alone, turn off all bot slots and choose **Explore arena**.

- **AI bots**. Open a bot slot and confirm a character to enable it and open **Bot settings**. Set its health, movement speed, personality, aggression, accuracy, reaction time, and recovery rate there. Use **Playing** to turn a slot off. Press **Esc** to return to the four bot slots. Choose **Randomize bots** at the bottom of the list to enable all four slots and draw a character for each. Team modes assign two bots to MI6 and two to Phoenix. Then return to **Match options** to start the match.
- **Game rules**. Set **Duration** to a time limit or leave it **Unlimited**. Set the score limit for Arena, Team Arena, Capture the Flag, Uplink, Industrial Espionage, GoldenEye Strike, Assassination, and both hill scenarios. In Demolition and Protection, the duration applies to each round and the limit sets how many rounds a team must win. In Top Agent, set **Lives**. The clock stops while you pause. If time runs out, the player or team in the lead wins, and a tied lead is a draw.
- **Player modifiers**. Choose a weapon preset, build a **Custom** set, or change professional mode and location damage. Weapon sets control starting weapons and the map's weapon slots. Bots start with the first weapon they can use from the set and can collect weapons, ammo, and armor during play. **Random** draws five distinct weapons at the start of each round and uses that set through all respawns. Open **Weapon Set** to see weapon images and the selected map’s pickup counts for **Starting**, **Common**, **Standard**, **Specialist**, and **Signature**. Use Left or Right to change the preview, Enter to confirm, or Esc to go back. To use the inline selector, set `weapon_set_preview = false` under `[ui]` in `nightfire.ini`.
- **Custom weapon set**. In the full-screen picker, cycle left from **Normal** to **Custom**, then select a row to choose its weapon. The catalog offers supported multiplayer weapons. The Starting row offers weapons both you and bots can spawn with. **Use this set** saves the five slots locally and applies them to the match. You can repeat a weapon across slots to give it more pickup locations. Sets from [plugins](plugins.md) appear before **Custom** and do not change the set you saved. **Back** leaves before saving. The Custom set uses the Normal mounted gun when fixed gun emplacements are enabled.
- **Team ID**. This option under **Player modifiers** is on by default. It shows character names above teammates and opponents in view, colored blue for MI6, red for Phoenix, and neutral in free-for-all. Walls hide the labels.
- **Environment**. Choose **Random** (the default), **Near**, or **Far** under **Respawn**. Players and bots use the map's spawn positions and facing directions when entering or respawning. **Near** favors the spawn closest to a living opponent. **Far** favors the spawn whose closest living opponent is farthest away. With no living opponent, the game picks a point at random.
- **Fixed Gun Emplacements**. Turn this on to add mounted guns where the map has placements. Approach a gun and press Action to mount it. Aim and fire with your normal controls, then press Action to dismount.
- **Explosive Scenery**. Turn this on to add the map's destructible props, including explosive barrels.
- **Grapple**. This option is under **Environment** and is on by default. Press **1** with default keyboard bindings or select the grapple on the weapon wheel. Aim at a map anchor and hold Fire to pull yourself toward it.
- **Mini-Vehicles**. Choose **Off**, **Tanks**, **Helicopters**, or **Random**. Random picks a type at each vehicle placement. Approach a vehicle and press Action to take remote control. While you drive or fly, your agent stays behind and can take damage. Use movement controls to drive the tank and aim controls to turn its turret. For helicopters, use look controls to aim and move forward or backward along that angle. Use Jump to climb and Crouch to descend vertically. Press Fire to shoot or Fire mode / attachment to launch a rocket. The ammo display shows the remaining rockets and gun heat. Press Action again to leave remote control and destroy the vehicle. Your agent re-equips the weapon they were carrying. Each vehicle returns to its original position after 30 seconds. Sub Pen has no vehicle placements. Ravine leaves vehicles off.
- **Special features**. This page in **Match options** holds extra options, which are off by default. The host's choice applies to every player in the match. The options are **Wobbly Pelican**, **Dizzy Walrus**, **Fuzzy Teapot**, **Sleepy Cactus** and **Jolly Pickle**. When hosting from the command line, add `--arena-wobbly-pelican`, `--arena-dizzy-walrus`, `--arena-fuzzy-teapot`, `--arena-sleepy-cactus` or `--arena-jolly-pickle` to turn one on. The **Extra action** key (T by default) is only used by some of them.


The radar rotates with your view and shows a grey dot for each living opponent when radar is enabled. Contacts beyond 50 metres appear at its edge. The Arena HUD shows your credited kills and deaths. An environmental death counts as a death without awarding a kill.

During a round, press **Esc** to pause. **Restart Mission** starts a fresh round with the same settings, and **Quit Mission** returns to the main menu. Confirm with **Yes**.

When the round ends, **Match results** shows standings, kills, deaths, and the scenario's objective score or remaining lives. Use **Play again** to start a fresh round with the same settings, **Match options** to change the setup, or **Main menu** to exit multiplayer. Press **Esc** or the controller's back button to return to Match options.

**Quick Game** starts a ten-minute Arena match with a ten-kill limit and three bots. It chooses a map from the arenas with bot navigation, including maps from plugins.

Online matches support two to four players, each with their own character and viewport. See [Direct internet multiplayer](#direct-internet-multiplayer) for hosting and joining. Local split-screen remains open.

## Bot behavior

Team Player bots pursue the flag or hill when a nearby fight allows it. Guardians follow and defend teammates, including flag carriers. Judges favor the highest scorer, Assassins favor wounded opponents, and Vengeful bots remember the last opponent that eliminated them. Berserkers favor nearby fights. Collectors look for supplies, and Greedy bots will pursue pickups farther away and under more pressure.

Bots choose weapons based on distance, damage, rate of fire, and remaining ammunition. They carry spare ammo, take time to reload, and look for a pickup if they run out. Aggression affects firing bursts and how close a fight must be to interrupt an objective. Accuracy affects shot placement, reaction time controls the delay before a bot can fire on a target, and recovery rate controls the duration of stuns.

A bot that neither moves nor sees its target for three seconds gives up on that target for eight seconds and picks another opponent. This happens when the nearest opponent is on another floor or behind a wall and no route reaches it. Without it, the original AI waits in states that only end when the campaign player moves, and nearby bots could stand facing each other indefinitely. A bot that ends up just off the navigation graph walks back to where it last had a route, and a bot with no ammunition searches the whole map for pickups. When a player's weapon runs dry in Arena, the hand switches to the next owned weapon with ammunition, in the order of the next-weapon command. The original only searches its 18 campaign weapons, which the explosive weapon sets do not use, so an empty launcher used to stay in hand. Kill messages use the game's own text: the killer sees "Killed %s" and a suicide shows "%s eliminated self". Other kills show "%s killed %s", which the port adds because the original shows each player only their own kills. Bots fire explosive weapons from the blast radius plus one meter, which is 9 m for the grenade launcher. Closer than that, a bot with only explosive weapons backs away from its target until it can fire. Before, the limit was 12 m and the original AI closes to 6 m, so two bots armed only with grenade launchers would stand face to face aiming without firing. The pause between bursts counts from the later of the last shot and the current tick, so bursts that could not fire do not keep postponing the next shot.

## Team Arena

In **AI bots**, enable at least one opponent, then choose each bot's **Team** in its settings. A 2v2 starts with Bot 1 and Bot 3 on the opposing side and Bot 2 on your side when all three are enabled. To change sides for a bot, select its **Team** row. **Friendly fire** is off by default and can be changed in **Player modifiers**.

Teams score one point per opponent eliminated. A team kill or self-inflicted death costs the team one point. A death without an attacker awards no point. The first team to the score limit wins. The HUD shows your team's score first, followed by the opposing score and your own kills and deaths. Radar shows MI6 in blue and Phoenix in red. Initial spawns and respawns use points assigned to each player's team.

## Uplink

Choose **Uplink** and pick a team. Each arena with bot support has three neutral satellite dishes. Walk up to a dish to claim it for your team. An opponent can take it when your team is off the dish. The dish, its radar marker, and the HUD indicator show who controls it. Gray is neutral, blue is MI6, and red is Phoenix.

Each dish generates one point per five seconds for its team. Two dishes score twice as fast, and three score three times as fast. Kills and deaths appear in the match results alongside each agent's contribution from the dishes they claimed. The first team to reach the score limit with the lead wins. A timed match uses the same score when time expires.

## Industrial Espionage

Choose **Industrial Espionage** and pick a team. Follow the gray disc marker on radar, then carry the disc to your team's computer terminal. The delivery earns one point for your team and unlocks the next weapon you do not own from the match's weapon set. A new disc appears at a randomly chosen location. Kills and deaths are tracked separately from deliveries.

The disc drops when its carrier dies. Either team can recover it. After 30 seconds on the ground, it returns to its previous spawn point. Radar shows both team terminals, and the HUD shows the disc icon while you carry it. Bots collect and deliver the disc, protect teammates carrying it, and target opposing carriers. Industrial Espionage is available on the seven maps that support bots.

## Demolition and Protection

Choose **Demolition** to play with MI6 attacking and Phoenix defending. **Protection** swaps those roles and uses the target on MI6's side. The attacking player starts with two satchel charges. The team earns a round by destroying the dish, and defenders earn a round when the timer expires. The dish and agents reset between rounds. Set **Rounds to win** and **Round duration** under **Game rules**.

The HUD shows remaining time and target health. Bots on the attacking side navigate to the dish and plant a charge. Defending bots gather near the dish and fight approaching opponents.

## GoldenEye Strike

Find both key halves for your team. One agent can collect both, or two teammates can collect one apiece. Completing the key triggers an orbital strike on a living opponent. A strike scores one team point. If a carrier dies before the key is complete, their half respawns at a map location. Radar shows the halves and the HUD indicates which ones your team holds.

## Assassination

The match assigns an assassin and a target. The assassin earns five points for killing the target. The target earns three for killing the assassin and takes over the role. Other agents can take over by killing the assassin. The game then selects a new target. Ordinary kills and deaths are tracked separately.

## Top Agent

Choose **Top Agent** on any arena with bot support. Each death uses a life. Agents respawn while they have lives left. The last surviving agent wins. If time expires or the local player runs out of lives with multiple bots still in play, the agent with the most remaining lives wins. A tied lead is a draw.

## Capture the Flag

Select **Capture the Flag** and choose your team. Walk into the enemy flag to pick it up and carry it to your base to score, even if your own flag is away. If a carrier dies, the flag drops where they fell. Touch your dropped flag to return it to base. A dropped flag returns after 30 seconds. The first team to reach the score limit wins.

The HUD displays team captures and personal kills and deaths. Radar shows flag locations, and the flag icon appears when you carry the enemy flag. Bots attempt to steal and capture flags, return dropped flags, and fight nearby opponents. Capture the Flag is available on the seven maps that support bots.

## King of the Hill

Choose **King of the Hill** for free-for-all play or **Team King of the Hill** for team play. Follow the gold radar marker to the map’s hill. Each living agent inside earns one point per five seconds spent in the zone, including while enemies are inside. Time accumulates across visits. Enemy eliminations earn one point. Self-inflicted deaths and team kills cost one point. In Team King of the Hill, teammates contribute to one score.

The default **Score limit** is 10 and can be changed under **Game rules**. A player or team wins once they reach the limit with the lead. The HUD displays the hill score alongside kills and deaths. Both scenarios are available on all seven arenas that support bots.

## Developer notes

`--solo-arena <map hash>` opens an arena directly for development. Arena sessions use an in-memory card to keep playtest progress out of campaign saves. Map, scenario, and character entries come from `mp_level`, `mp_scenario`, and `mp_characters` in the PS2 executable. The executable has separate handlers for joining, choosing a scenario, configuring bots, and changing rules, player modifiers, and environment options. Its team HUD displays both teams' scenario scores above the individual kill and death counters.

### Participant model

The match roster has stable slots 0–3 for humans and 4–7 for bots. Slots can be empty. Each occupied slot has its own team, skin, and starting health. `Rules` describes the roster and match settings. `Round` tracks the effective participants, scores, time, lives, and respawns. Human bodies use the engine's player tables. Bot bodies and AI keep their own tables.

A competitive match can start with two humans and no bots. Bot navigation still gates bot spawning, including on Ravine. The normal menu configures one human, and the local camera, HUD, audio listener, and input device can be assigned to a human slot independently of the roster.

Run `nf_loader_check <disc> --arena-participants` to exercise real player objects through scripted gameplay input. The probe checks movement, reciprocal kills and respawns from both local viewpoints, a four-human and four-bot roster, friendly fire, a human flag capture, a Protection round reset, and a bot-free match on Ravine.

The menu still needs controller assignment for additional human slots. The scripted probe sets the local slot before loading each match. The port keeps a single viewport, and it still shares engine state such as aim options and some camera and audio effects across players.

Run `nf_loader_check <disc> --arena-bot-stall <map hash> [seconds] [seed]` to watch one standing human and four bots in Arena. The probe reports each bot that spends five seconds without moving a meter or spending ammunition while an opponent is within 20 m, with its AI state, target, sight, route, weapon timing, and last navigation point. `nf_loader_check <disc> --arena-empty-switch [weapon hex]` gives the human one round in that weapon (default 0x2c) and a loaded grenade launcher, fires until the weapon is empty, and checks that the hand switches to a weapon with ammunition. `nf_loader_check <disc> --arena-bot-close <meters> [weapon hex]` places two bots that distance apart in the open on Skyrail, optionally armed with only one weapon, and prints their state every half second. `--arena-bot-close 1.5 2c` reproduces the grenade-launcher standoff. Set `NF_STALL_TRACE=1` to print 90 ticks of firing state after a report where the bot sees its target. Before the stall fixes, seven bot maps with two seeds over ten minutes reported 84 stalls, some lasting 20–47 seconds. Afterward, they reported 27, most of them slow fire cadence or step animations.

### Tick input and simulation checks

`PlayerTickInput` contains mapped gameplay actions, look deltas, zoom steps, and one-shot weapon commands. Live network samples carry base mouse sensitivity and inversion in the deltas and an aim multiplier for the simulation tick. Recorded replays can supply already resolved deltas. A supplied tick provides all human slots and uses the same gameplay code and button-edge handling as device input. The engine can also observe the effective input from the local keyboard, mouse, and controller. Menu navigation, pause, and the weapon wheel overlay stay local. Arena weapon-wheel selections enter the simulation on the next tick. The disc-backed participant probe replays a captured sequence with a different local camera and checks movement, aim, and weapon selection.

Run `python3 tools/check_arena_ticks.py <path-to-nf_loader_check> <disc>` to compare a duel, Capture the Flag with a bot, an eight-participant Arena match, Protection through a round reset and final result, a mini-tank through driving, firing, and respawn, and grapple shots from several sides of each grapple point. Each scenario runs through the normal game loop in separate processes with different local viewpoints, window projections, draw rates, input arrival times, and pre-match RNG and clock history. The probe compares participant state, projectiles, scores, respawns, RNG, and objectives on every tick. It checks that changing one input tick changes the trace and that changing the match seed changes the starting spawn assignments.

With a universal macOS build on Apple Silicon, add `--secondary-arch x86_64` to run the second process through Rosetta.

An explicit `Rules::seed` initializes the gameplay RNG and simulation clock before loading the arena. Seeded matches use a fixed 60 Hz simulation step and a shared aiming projection. A future match coordinator can provide the same seed to each peer. The ordinary menu leaves the seed unset.

`ArenaTickBuffer` accepts input for the participating humans in any arrival order and releases complete ticks in sequence. The game loop can wait for the next complete tick without advancing the match clock. The participant probe exercises a delayed input and a complete future tick through the normal game loop. The ordinary menu continues to use immediate local input.

Match rules can also provide per-human gameplay controls, including aim style, aim and crouch toggles, auto-center, remembered zoom, automatic weapon switching, and aim assist. These rules take precedence over the machine's preferences when set. Device bindings and sensitivity remain local.

Arena drawing and HUD use a presentation RNG. Arena participants keep full animation, gravity, and collision updates, including the aiming pose that determines where projectiles start. The traces cover those scenarios and fields.

### Localhost multiplayer

Run the same build and disc in two terminals on the same computer. Start the host first, then join using the same port.

```sh
"$nightfire" --disc "$disc" --arena-host 24680 --solo-arena 07000024 --arena-score-limit 3
"$nightfire" --disc "$disc" --arena-join 24680
```

Set `nightfire` to the app executable and `disc` to the ISO path. The command line lets the host choose the map, score limit, and seed. Omit the map to use Skyrail, or use `--arena-seed` to reproduce a match. Arena supports two to four human players with one first-person view per app.

Each host and guest sees **Choose Character** before connecting. Pick from the multiplayer roster on the disc using the mouse, the arrow keys and Enter, or the controller. Escape backs out. Confirm the host's character first so the lobby starts listening. You can also use `--arena-character 0` to pick Bond directly or provide another numeric character ID for automated runs.

Add `--arena-players 3` or `--arena-players 4` to the host command. Run the same guest command once per additional player. The count includes the host and defaults to two. Each guest connects only to the host, which assigns a player slot and relays messages between guests.

Add `--arena-bots 4` to the host command to include four bots. The host can set zero through four bots, with zero as the default. They use the disc character roster and the existing Arena AI with default settings. Ravine supports human matches only because it has no bot navigation graph.

For Team Arena, add `--arena-mode team-arena` to the host command. The host and guests alternate between MI6 and Phoenix in join order, then bots fill the remaining seats in the same order. Guests inherit the selected mode, teams, and rules. Friendly fire defaults to off. Add `--arena-friendly-fire` to a team match to enable it.

Use `--arena-mode king-of-the-hill` for free-for-all or `--arena-mode team-king-of-the-hill` for team play. The selected map must have a hill. Both use the same hill scoring as local multiplayer.

Use `--arena-mode capture-the-flag` to play Capture the Flag on a map with both flags and bases. Enemy kills count in personal stats. Captures determine the team score.

Use `--arena-mode demolition` to attack as MI6 or `--arena-mode protection` to defend as MI6. The host can set the number of rounds to win with `--arena-score-limit` and the time per round with `--arena-round-minutes`. Rounds default to ten minutes. The selected map must have a dish for the mode.

Add `--arena-mini-vehicles tanks`, `helicopters`, or `random` to the host command to enable mini-vehicles. They default to off. Use Action to take or leave remote control, and use the mouse or look controls to aim. Random assigns each placement from the shared match seed.

Use `--arena-mode uplink`, `industrial-espionage`, or `goldeneye-strike` for dish control, disc deliveries, or the orbital strike. The map needs the objective placements for the selected mode.

Use `--arena-mode assassination` for changing assassin and target roles, or `--arena-mode top-agent` for last-agent-standing play. The host can set the life count with `--arena-lives`. Top Agent defaults to ten lives per participant.

Every player can choose **Play again** on the results screen to replay with the same setup and seed. The rematch starts once everyone has agreed. During a match, Escape or the controller's Start button opens the leave confirmation while the match continues. If one player leaves or disconnects, the match ends for everyone.

### Lobby between matches

Players stay connected after a match, so the next one needs no new invitation. **Lobby** on the results screen, or in the leave confirmation during a match, takes the players back to the lobby. Players still reading verified results stay there until someone sets up a match. **Main menu** and **Disconnect** end the player's own connection.

In the lobby any player can choose **Host Next Match**, whoever hosted before. The first to ask gets the setup screen, which starts from the last match's settings with rows to change the map, scenario and handicap, and the others see who is setting it up. **Start match** sends the setup to everyone. Each game checks the map, the plugin and the characters before accepting, and the match starts once all have accepted. A refusal, a player leaving or 30 seconds without an answer returns everyone to the lobby with the reason. **Change Character** is available to every player while they wait.

The player who made the original connection still relays all messages, even when someone else hosts the match. If that player disconnects, everyone is disconnected. If another player leaves, the rest stay in the lobby. New players cannot join a lobby after its first match, and the input delay stays the one measured for the first connection.

`src/net/arena_lobby.cpp` holds the lobby's rules without any sockets. `NetworkArena` in `src/app/tcp_arena.cpp` connects them to the transport and creates a new `ArenaSession` for each match. Matches are numbered, and each has its own range of rounds, so late messages from an earlier match are dropped. `tests/test_arena_next_match.cpp` and `tests/test_arena_lobby.cpp` cover this. Add `--lobby` to the desktop checker to play three matches over one connection through the real menus: the scripted duel, a match hosted by the guest with another map and score limit, and one hosted by the first host.

The app starts collecting mapped local input once all participants have loaded and verified the same initial state. Input submission and simulation run on a 60 Hz schedule independent of the render cap. The app polls the network and collects input between capped frames. When processing falls behind, each pass can submit up to four inputs and execute up to four ready ticks in order. Each step waits for every human player's input and for the local player's input to be sent. Each app simulates the bots from the shared setup and current match state. The 32-tick submission limit bounds the input queue. Rendering and simulation still share an application thread, so a blocking frame can briefly postpone both.

The host can add `--arena-input-delay-ticks N` to the usual launch command. The setting is shared by every player and accepts 0 through 15 ticks, with a default of 0. At 60 Hz, 2 ticks give input about 33 ms to arrive and 3 give it 50 ms. During the first N ticks of each round, every peer applies neutral input while sampling and sending input for later ticks. A late input still blocks its tick. Rematches reuse the same delay.

`--arena-delay-ms` is a testing option that delays delivery. It is independent of the host's input buffer. To compare buffer sizes in the desktop checker, run it with `--delay-ms 40 --input-delay-ticks 0`, then with 2 and 3. The logs report the configured delay, the peak local input lead, and opportunities where the next scheduled tick was blocked waiting for input.

In a same-Mac test with 40 ms of artificial delivery delay, the host recorded 1,510 blocked checks with no buffer, 1,488 with 2 ticks, and 17 with 3 ticks across a match and rematch. All three settings produced the same 1,518 simulation ticks.

A bare port uses IPv4 loopback. Mouse sensitivity and bindings are local. Arena applies the mouse aim multiplier and zoom at the tick that consumes each sample.

The session in `src/net/arena_session.cpp` accepts complete messages from reliable, ordered logical peer links. It uses the host-assigned human slots and a monotonic timestamp supplied by the caller. The wire codec and TCP adapter handle framing and connection setup. The host verifies that each guest sends only for its assigned slot. In-memory tests cover four human slots, delayed input, blocked sends, timeouts, early rematch readiness, and stale messages from a previous round.

Run `python3 tools/check_localhost_arena.py "$nightfire" "$disc" --logs build/localhost-duel --delay-ms 110` for a scripted Skyrail duel and rematch over actual sockets. Both app processes use the local input collector. The test checks movement, gunfire, reciprocal kills, respawns, and the final 2–1 result in each round. It compares each tick while delaying the guest's outgoing input. It also checks that both players return to the main menu when the host leaves after the rematch.

Add `--players 3` or `--players 4` to run a full match and rematch with more instances. The checker compares all traces and scores, verifies distinct assigned slots, and checks that everyone returns to the menu when a guest leaves. Supply `--characters 0 1 2 3` with `--players 4` to exercise four different character selections and verify each model loads in both rounds.

Use `--mode team-arena --players 4` in the checker to verify a 2v2 match and rematch. The fixture tests shots against a teammate, enemy kills, team spawn groups, respawns, and the final team score.

Use `--mode king-of-the-hill` or `--mode team-king-of-the-hill` in the checker to verify both opponents scoring on a contested hill, progress carrying over between visits, and the 2–1 final result.

Use `--mode capture-the-flag` in the checker to exercise pickup, a carrier dying and dropping the flag, its return by a defender, and a capture after respawn.

Use `--mode demolition` or `--mode protection` to test both sides of the assault rules. Two human instances exchange weapon selection and firing inputs. The checker verifies a satchel detonation, a defender win after the full one-minute round, fresh loadouts and a restored dish between rounds, and a 2–1 match followed by a rematch.

Use `--vehicles tanks` or `--vehicles helicopters` in the checker to verify guest control, steering and aiming, both weapons, exit, and reappearance at the original placement.

The checker also accepts `--mode uplink`, `--mode industrial-espionage`, and `--mode goldeneye-strike`. It checks Uplink ownership and score income, a dropped disc and the delivery weapon reward, and a completed key that calls a strike and resets both halves.

Use `--mode assassination` to verify role changes and role points. Use `--mode top-agent` to verify a respawn on the remaining life and elimination after the last life.

Add `--bots 2` or `--players 4 --bots 4` to check a match and rematch with bots. The checker compares bot characters, movement, shooting, deaths, respawns, and scores on every peer.

For a mixed-rate pacing check, use `--players 4 --fps 30 45 60 120 --render-stall --delay-ms 250`. The checker caps each process separately, blocks the first guest for 120 ms during the first round, checks that it catches up, and compares both rounds tick by tick. Each process logs effective simulation and render rates and the largest tick batch.

In the Apple Silicon localhost check, the four processes matched all 2,922 ticks across two rounds at 59.4 ticks per second with the 250 ms send delay and 120 ms render stall. The two-player check without artificial delay sustained 60.1 ticks per second with the host rendering at about 30 FPS. The previous one-tick-per-frame loop had a 30-tick-per-second ceiling at that render rate.

### Local mouse look

**Instant mouse look** previews both freshly collected movement and movement already sent for future simulation ticks. It rotates the local view and viewmodel, using the current simulated aim and zoom to estimate pending movement. Each committed tick removes its deltas from the preview. View restrictions, menus, death, and respawn suppress old pending movement in the preview. A change in aim or zoom can correct the estimate when the simulation catches up. Shots and other players use the shared simulation state.

Use `--no-instant-mouse` to disable the preview. It also works with frame interpolation off. The desktop checker can inject repeatable mouse movement with `--look-preview on`. Use `off` to compare authoritative traces or `no-interp` to exercise the preview with interpolation disabled.

In the same-Mac test with 3 buffered ticks and 110 ms of artificial input delivery delay, the guest showed input for tick 26 while the simulation was at tick 19. The preview-on, preview-off, and interpolation-off runs matched all 1,518 simulated ticks.

### Input over UDP

ENet sessions send inputs as unreliable packets on their own channel. Each packet repeats every input the peer has not acknowledged and carries an acknowledgement for the other direction, so the next packet repairs a loss. Repeated inputs are encoded as differences from the previous one, up to 1,100 bytes per packet. A peer sends new input as soon as it samples it and repeats unacknowledged input every 25 ms while it has nothing new. The host forwards batches between guests without waiting for its next frame. Setup, Ready, state hashes, the final result, and rematch votes stay on the reliable channel. A retransmitted hash does not hold up inputs. The packets are unsequenced, because ENet sends the 65,536th sequenced unreliable packet as a reliable one. That used to end a connection after about 18 minutes of play, counted over all matches of a lobby. TCP sessions still send one reliable message per input.

An invitation host sends 80 unreliable probes, 50 ms apart, to every guest before it sends the setup. The input delay covers half of the median round trip, the distance from the median to the 90th percentile, and one and a half ticks for sampling and polling. Guest-to-guest input adds both links and one more tick for the relay. The result stays between 3 and 15 ticks. A short burst of late packets does not change it. `--arena-input-delay-ticks` skips the measurement. The host logs `Arena connection` for each guest and the chosen delay.

The peer that finishes loading last starts its clock up to one network trip before the others. Without a correction that peer would need a buffer for the whole round trip. Each batch carries the sender's input clock and how far that clock leads the clock values it receives. Half the difference between two peers' leads is their clock offset. The peer that is ahead runs its 60 Hz schedule 25% slow until they line up and logs `arena_clock_slip`. This changes only pacing. The simulation step and the consumed inputs stay the same.

### Round diagnostics

Redirect each process's terminal output to its own log. An `arena_stats` line appears when an active round finishes or is interrupted. It includes the effective tick and render rates, configured input delay, mean and peak queued local ticks, total and longest input stall, and longest render pass. The mean input lead is sampled just before executing a tick, so it includes the input for that tick.

Capture-to-simulation latency measures the elapsed time from collecting a local input frame to consuming it on its assigned tick. `input_samples` counts the consumed samples after the neutral startup prefix. The log reports mean, median, 95th percentile, and maximum latency for each peer's own inputs. The percentiles use 1 ms buckets through the first second and 100 ms buckets above it, with an overflow bucket starting at 16 seconds. Mean and maximum use the measured durations. The clocks and measurements stay local. Instant mouse look can preview an input before its simulation tick, and hardware event and display timings are separate from this measurement.

`input_lead_counts` lists the number of ticks observed at each queue depth, starting at zero. The mean and maximum schedule lag describe how late ticks started relative to the local 60 Hz timeline. `behind_schedule_ms` counts elapsed time with a tick at least one period overdue, and `longest_catchup_ms` records the longest continuous overdue interval. Mean and maximum tick processing times cover the game loop step. Rematches start a fresh set of measurements.

An `arena_peer_stats` line for each other player reports the mean round-trip time, jitter, and times spent waiting for that player's input or waiting to send local input to that player. Jitter here is the mean absolute change between successive round trips. Guest-to-guest probes pass through the host. These are application-level timings and include polling, relay, and response queue delays. The TCP session does not report packet loss.

Input stalls start when the app observes a due simulation tick blocked on input. It checks at each poll and counts overlapping blockers once in the round's total. Per-peer wait times can overlap. A match can sustain nearly 60 ticks per second while often waiting on an overdue tick. The longest render pass gives a separate measure of rendering work or a blocked presentation. If rendering interrupts polling during an input stall, the observed stall includes that time.

The desktop checker validates the round and peer reports in new runs. Use `--compare-only --diagnostics` to check saved logs. To compare buffering, use `--fps 30 45 --delay-ms 40 --input-delay-ticks 0` and repeat with 2, 3, and 6 ticks. Use `--render-stall` to check attribution and schedule recovery during a 120 ms render delay.

In a same-Mac comparison with 40 ms of artificial input delivery delay, the host recorded 25.3 seconds of observed input wait across two rounds with zero buffering and 0.23 seconds with a three-tick buffer. Both settings produced the same simulation trace.

A capture-to-simulation run on one Apple Silicon Mac used a 30 FPS host, a 45 FPS guest, and 40 ms of artificial delay on guest inputs. Latency figures show the host's per-round percentiles. Wait and schedule times are host totals across the match and rematch.

| Buffered ticks | Median latency | 95th percentile latency | Input wait | At least one tick behind |
| ---: | ---: | ---: | ---: | ---: |
| 0 | 41–43 ms | 46–65 ms | 25.234 s | 25.322 s |
| 2 | 41 ms | 45–50 ms | 13.048 s | 0.857 s |
| 3 | 50 ms | 51 ms | 0.095 s | 0.061 s |
| 6 | 100 ms | 100 ms | 0 s | 0.045 s |

All four configurations ran at about 60 ticks per second and reproduced the 1,518-tick scripted trace. In this test, three ticks absorbed most of the artificial delay with half the median capture-to-simulation latency of six ticks.

With zero configured buffering and zero artificial delivery delay, the two-player host had a 2 ms 95th percentile in both rounds. A four-player run with three buffered ticks, 110 ms of artificial delay, and a 120 ms pause on one guest matched all 2,922 ticks at about 59.9 ticks per second. The host still spent essentially both rounds at least one tick behind its schedule, with 107–112 ms median input latency. With zero artificial delivery delay, the guest's 120 ms render pause produced 133 ms peak schedule lag and a 120 ms continuous overdue interval. These runs measured loopback on one Mac.

### Direct-IP multiplayer on a LAN or VPN

The desktop build includes ENet 1.3.18 for reliable UDP. Add `--arena-transport enet` to both launch commands to use UDP. The same lobby handshake, match setup, state checkpoints, and rematch flow work over either transport. TCP is the default for direct-IP development commands. A bare port binds or connects on loopback for either transport.

Run the scripted desktop checker with `--transport enet` to compare UDP runs. On Apple Silicon, TCP and ENet matched the same 1,518-tick duel and rematch, and four ENet participants matched all 2,922 ticks with 40 ms of artificial guest input delay.

Use the same build and supported disc on every computer. Set `endpoint` to the host's IPv4 address on the shared network and a free TCP port. Use that same value on every guest. The host binds to the address you provide and gives the lobby up to two minutes to fill after the host confirms their character. A guest who leaves before the lobby is full frees the slot. A failed handshake, such as a build mismatch, still closes a direct-IP lobby.

```sh
endpoint=192.168.1.20:24680
# Host
"$nightfire" --disc "$disc" --arena-host "$endpoint" --solo-arena 07000024 --arena-score-limit 3
# Guest
"$nightfire" --disc "$disc" --arena-join "$endpoint"
```

For a native two-process test on one machine, add `--address 192.168.1.20` to the checker above, using an address assigned to that machine. To run the deterministic test on two machines, start these commands on the host and guest respectively.

```sh
"$nightfire" --disc "$disc" --arena-host "$endpoint" --arena-test-duel --arena-seed 0x52cb9df2 --novsync --width 640 --height 480 > host.log 2>&1
"$nightfire" --disc "$disc" --arena-join "$endpoint" --arena-character 0 --arena-delay-ms 110 --novsync --width 800 --height 480 --fov 72 > guest.log 2>&1
```

Put both logs in one directory and compare them with `python3 tools/check_localhost_arena.py --compare-only --logs <directory> --delay-ms 110`. A two-machine playtest, reconnecting to an interrupted match, and broader determinism coverage remain open.

### Direct internet multiplayer

Open **Multiplayer → Host Online Game**, choose the player count, map, mode, character, and rules, then select **Open lobby**. The host app binds a UDP socket and attempts a temporary UPnP mapping, followed by NAT-PMP if needed. If the router assigns another port, the invitation uses that port. The app renews the lease while hosting and removes it on clean exit. It also queries STUN from the gameplay socket. The default discovery endpoints are Cloudflare and Google, and a successful guest connection confirms reachability.

Select **Copy Internet Invitation** in the lobby and share it privately with the other players. They can choose **Multiplayer → Join Online Game**, paste the invitation, select **Connect**, and choose a character after the compatibility check. Once everyone has accepted the setup, the host selects **Start Match**. Either side can cancel while waiting.

Players can join and choose characters in any order. One player on the character page doesn't hold up the others. If a player leaves before the lobby is full, the host's player count goes down and the slot opens for another player, or for the same player joining again with the same invitation. Once the lobby is full, a player who leaves closes it, and the host needs to open a new one.

Before sending the setup, the host spends about four seconds measuring the round trip to every guest and picks the input delay from it. See [Input over UDP](#input-over-udp).

To play with two instances on one computer, select **Copy Same-Computer Invitation** in the host lobby. Paste it into **Join Online Game** in the second instance. This code uses the host's loopback address and local UDP port. It works even if public endpoint discovery yields no usable address. Both instances share the same lobby and match settings.

The invitation has 16 Crockford Base32 characters, displayed in four groups of four. The 80-bit payload packs a two-bit format version (initially 0), a 32-bit IPv4 address, a 16-bit UDP port, a random 24-bit token, and a six-bit CRC-6/GSM checksum. Fields are written most-significant bit first. The checksum covers the preceding 74 bits. Case, whitespace, hyphens, and the usual Base32 lookalikes are accepted. Both players need a build that supports compact invitations.

The host checks the token before assigning a slot. Tokens are checked one connection at a time, and failed authentication delays the next check by at least half a second across the lobby. After 16 failed checks the lobby closes, and the host can open a new one with a fresh code. The token authorizes entry to that lobby over plain ENet. Share the invitation privately with the intended players.

The one-code path requires a directly reachable IPv4 endpoint. If a firewall, double NAT, or carrier-grade NAT blocks incoming traffic, use a [return code](#return-codes) or have the other player host. STUN can discover an address and port even when incoming connections fail. TCP direct-IP over a LAN or trusted VPN is available in the development commands.

For a terminal run, use an automatically assigned UDP port or specify one explicitly.

```sh
"$nightfire" --disc "$disc" --arena-host 0 --arena-invite --arena-input-delay-ticks 3
"$nightfire" --disc "$disc" --arena-join-code "$invitation"
```

The explicit CLI `--arena-invite` command prints the available invitations. You can disable UPnP and NAT-PMP with `--arena-no-port-map`, disable STUN with `--arena-no-stun`, or replace the STUN list with up to four `--arena-stun hostname:port` options. Use `--arena-invite-endpoint IPv4:port` to advertise a known endpoint. The GUI keeps the invitation in the lobby and clipboard.

To test over a simulated internet link, add `--link RTT_MS JITTER_MS LOSS_PERCENT` to an ENet run of the checker, for example `--transport enet --invite --fps 60 60 --link 330 100 3`. The proxy in `tools/arena_link_proxy.py` applies loss in each direction and lets the delay drift like a busy connection. `--link-seed` changes the pattern. `--late host` or `--late guest` pauses that process for four seconds while it loads and checks that it finished last.

For an automated localhost check, run `python3 tools/check_localhost_arena.py "$nightfire" "$disc" --transport enet --invite --fake-natpmp --input-delay-ticks 3 --fps 30 45 --logs build/arena-online-check`. The checker runs local NAT-PMP and STUN fixtures, verifies that the same-computer code uses the bound gameplay port and that the internet code uses the mapping's alternate port, checks mapping renewal and removal, rejects a different token, then joins with the same-computer code and checks a match and rematch. Omit `--fake-natpmp` to exercise hosting without a usable internet endpoint. The pinned dependency archives are fetched by CMake for desktop builds. Their licenses ship in the release notices.

For a public internet playtest, use the same build and equivalent disc data on two physical computers on different networks. Run a match and rematch, switch hosts, and compare the `Arena reachability`, `arena_stats`, `arena_peer_stats`, and checkpoint logs from both computers. Remove any invitation lines before sharing CLI logs. Public internet reachability and behavior with physical routers remain to be verified.

#### Connection messages and the log

When no router port is open, the lobby still offers the public endpoint found by STUN and says why reaching it is uncertain. `src/net/arena_connect_status.*` picks the text from the errors of both mapping methods. UPnP and NAT-PMP can fail differently, so the result that proves most about the router wins.

- **The game could not reach the local network.** The system refused to send with "no route to host" (`EHOSTUNREACH`) and the router gave no reply at all. miniupnpc prints a send error but returns only a generic socket error, so the port repeats the search once from its own socket to read the reason. On macOS the text points to **System Settings > Privacy & Security > Local Network**. A missing permission is the likely cause, but macOS has no general call to confirm it.
- **The router did not answer.** The requests were sent and nothing came back, or only devices that are not routers replied.
- **The router does not offer it, refused, or gave an unusable reply.** The router replied. The log has the code.
- **The router has no public address.** A port was opened, but another router or the provider's network is in front of it.

A guest can tell these cases apart with the current protocol.

| The guest sees | Message |
|---|---|
| No ENet connection | The host did not respond, or the return code expired |
| The host closes the link before its handshake | Wrong or expired code, or a full or started lobby |
| The host accepts the link and stays silent | The host may be busy with another player |
| A different build or protocol version | Different versions of the game |
| Different `ACTION.ELF` or `FILES.BIN` | Different game data |
| The link closes after the guest is admitted | The host closed the lobby or the connection was lost |

The host closes the link the same way for a wrong code and for a lobby that is no longer open. Telling them apart would need a reason in the disconnect message, so the guest's text names both.

`nightfire.log` records each attempt as `Arena host +12.3s: ...` or `Arena join +12.3s: ...` lines, with the seconds since the attempt began. They cover the start, each stage, the mapping method or the reason it failed, whether STUN answered, guests connecting and being admitted, lobby expiry, cancellation, the error and stage of a failure, and the start of each round. A `map` line has the map with its plugin version, the scenario and the numbers of players and bots. These lines never contain invitations, tokens, or addresses. The `Arena reachability` line has the endpoints, as before.

On macOS 15 and newer, sending to the router or to a multicast address needs the user's Local Network permission. `NSLocalNetworkUsageDescription` in `Info.plist` supplies the text of the request. Raw SSDP does not need `NSBonjourServices`, and macOS does not require the multicast entitlement. The system can refuse the first request while its alert is still open, so hosting again after allowing it can work. The permission follows the code signature, and an ad hoc signature has no stable identity, so a rebuilt or updated app may need the permission again. Programs started from Terminal are allowed automatically, which hides the problem in tests run there. See Apple's [TN3179](https://developer.apple.com/documentation/technotes/tn3179-understanding-local-network-privacy).

### Return codes

A host whose router cannot open a port can still try to connect with a second code. If the host does not answer within three seconds, the guest's screen shows a return code with **Copy Return Code**. The guest sends it to the host and keeps the screen open. The host copies it and selects **Paste Guest's Return Code** in the lobby. Each guest who needs one has their own code. Other guests can keep joining with the invitation alone.

Three seconds covers the first three ENet requests (0, 0.5 and 1.5 s), so a reachable host answers before the code appears even if two packets are lost. The direct attempt continues after that, and the code disappears if it succeeds.

The return code has the invitation format, with the guest's STUN endpoint and the lobby's token. The host rejects a malformed code, a code with another token, its own invitation, and an endpoint that is not public. It then sends UDP probes to that endpoint from the gameplay socket every 150 ms for up to 30 seconds. The guest sends probes to the host at the same rate for up to five minutes, the life of the lobby. When a probe is answered, the guest opens the normal ENet connection to the address the answer came from. Token check, compatibility handshake and match setup are the same as on the one-code path, and so is the gameplay protocol.

Many routers forget an idle UDP mapping after about 30 seconds. While the lobby waits for players, the host repeats its STUN request every 15 seconds, which allows one lost packet. The guest's probes keep its own mapping open.

A guest asks two STUN services. If they report different endpoints, the router may use another port for each destination, and the screen warns that the connection may still be blocked. If no service reports a public address, there is no return code and the direct attempt runs for its usual 30 seconds. Some routers block both methods. Then the other player should host.

The attempt lines in the log report the STUN replies, each accepted or rejected return code, the probe counts and the result. They contain no address, code or token. In a terminal run, add `--arena-return-file PATH` on both sides. The guest writes its return code to that file and the host reads codes from its own file. Without the option, a terminal guest only tries the direct connection.

Run `python3 tools/check_arena_punch.py "$nightfire" "$disc" --logs build/arena-punch-check` for an automated check with two and three players. It places the game processes behind a simulated NAT on loopback that drops packets from any peer the process has not sent to. The checker confirms that the one-code path connects without that filter and fails with it. It then checks an exchange longer than the mapping lifetime, rejected codes, cancellation and retry, changed peer ports, lost, duplicated and forged probes, and a match and rematch. The loopback override, `--arena-test-punch-loopback`, only works from the command line and never applies to menu lobbies. Traversal through physical routers on two networks remains unverified.

### Two-code UDP connectivity probe

Build the standalone desktop probe with `cmake --build build --target nf_arena_probe`. It can run without the game data. It binds the ENet socket before STUN and keeps that socket through the code exchange, UDP probes, and reliable ENet handshake. It uses the existing compact code format. The return code carries the host's token and the guest's discovered endpoint.

On the host's machine, use a fresh return-code file path. The probe prints that path along with the host invitation.

```sh
return_dir="$(mktemp -d)"
build/nf_arena_probe host --return-file "$return_dir/guest-code"
```

On the guest's machine, paste the host invitation into the following command. Send its printed return code back to the host.

```sh
build/nf_arena_probe join '<host invitation>'
```

In a second terminal on the host's machine, use the file path the probe printed.

```sh
printf '%s\n' '<guest return code>' > '<path printed by the host>'
```

Each stage waits up to 120 seconds by default. Use `--timeout SECONDS` to change it and Ctrl+C to cancel. The two default STUN services are queried from each gameplay socket. Repeat `--stun HOST:PORT` to override them. The probe reports each observation, agreement across STUN services, rejected and accepted packet counts, the observed peer address and port, and the ENet result. It accepts a changed UDP source port at the advertised IPv4 address and verifies the token again over reliable ENet.

Use `--loopback` on both sides for a one-machine test. Use `--direct` on both sides to test the one-code connection path, and omit the return file in that mode. Run `python3 tools/check_arena_probe.py build/nf_arena_probe` for the local regression test. The fixture introduces a delayed exchange, inconsistent STUN observations, changed peer ports, dropped and duplicated probes, and malformed traffic.

A successful loopback run verifies the software path. For internet acceptance, run the two-code exchange from different networks using the default STUN services, record the result on each side, and keep the actual invitation codes private. When using the same router, its UDP hairpinning behavior also affects probes aimed at the public endpoints. [UDP hole punching](https://datatracker.ietf.org/doc/html/rfc5128#section-3.3)

### Shared match startup

Both apps exchange the protocol version, a simulation build ID derived from shared source files, and fingerprints of the complete `ACTION.ELF` and `FILES.BIN` bytes. The fingerprints depend on game bytes, so equivalent ISO and extracted copies match. An incompatible build or game-data error appears in the terminal before the map loads.

The host advances every guest through the handshake in one loop (`seat_guests` in `src/app/tcp_arena.cpp`) and reserves the first free slot when it accepts a connection. The slot is free again if that guest fails the handshake in an invitation lobby, or leaves any lobby after choosing. `tests/test_arena_lobby.cpp` covers this over loopback sockets without game data. Each guest submits its character ID after receiving a slot. The host resolves the selections against the disc roster and sends every guest the completed roster, map, and full `Rules` configuration. Each guest checks its own choice and validates the roster before loading. Each round, including a rematch with the same characters, starts only after the peers agree on the initial simulation hash.

Add `--startup slow`, `--startup build`, `--startup assets`, or `--startup state` to the desktop checker to test startup with a slow-loading guest or deliberately mismatched data. The normal scripted duel verifies that both apps use the host's selected health, duration, and Team ID settings on both rounds.

### Runtime desync detection

Network Arena exchanges simulation hashes every 30 completed ticks. Checkpoints are compared in round and tick order while normal input exchange continues. The hash covers selected shared state in ten components, including gameplay RNG, player and bot state, weapons, projectiles, pickups, map objects, objectives, and match timers. Field serialization uses stable participant and object identities and excludes rendering and local preferences.

The bot component includes weapon ownership, magazines and reserve ammo, armor, weapon readiness and stun timers, and the current and rejected pickup targets with their decision timers. It also covers the drone's sight counters and burst state. Pickup targets use the tracked objects' simulation-order IDs. The bot slot retains the opponent that last killed it, so a difference in a future revenge target can be detected while the bot waits to respawn. The disc-backed `--arena-participants` probe exercises these private-state checks and the exclusion of local camera projection.

Objectives include flag phases and bases, Uplink's credited capturer per dish, and the GoldenEye strike script's progress because it can trigger the strike early. The bot component tracks the current Uplink dish and per-dish retry timers. The existing match component covers score accumulation, assault intermissions, and Assassination roles.

The world component includes the mechanisms that can change later ticks, such as door and lock progress, switch uses and reset timing, moving platforms and triggers, destructible health and delayed channels, rigid-body motion, and mounted weapon aim, operator, heat, and fire timing. Traversal anchors and barrels use the same ordered identity lookup. Mounted weapon audio handles and local camera projection stay out of the hashes.

The disc-backed participant probe checks individual Uplink capture credit and retry timing, destructible health, and mounted weapon cooldowns. It also fires a mounted gun with two local viewpoints and compares the world and projectile hashes. The remaining audit includes lower-level bot navigation state, general script event queues, and references to untracked object types.

The finishing tick always carries a final checkpoint, including when it falls between periodic checkpoints. The match hash includes the result, winner or winning team, and final scores. Results can appear immediately, with **Play again** available once every peer agrees on the finishing tick and state. A finishing-tick disagreement or an unverified result after a disconnect ends the session with a notice.

Startup and rematch loading have 45 seconds to verify the initial checkpoint. During a match, the session reports required input, transmission, simulation, and checkpoint stalls after 15 seconds without the corresponding progress. Ping and Pong traffic do not extend these deadlines. Waiting for other players to choose **Play again** has no deadline.

When a checkpoint disagrees, the match ends and players return to the lobby, or to the main menu if the connection is gone. Each app that detects the mismatch shows an out-of-sync notice and writes an `arena_desync` diagnostic with the map, seed, round, first mismatching checkpoint, component hashes, and 30 ticks of consumed input per player. The first mismatching checkpoint identifies where a difference was observed, which may be later than its cause. The diagnostic also lists the values behind the participants and inventory hashes for every tick after the last matching checkpoint, in `arena_desync_state` lines for each player, with zero values left out. If the connection ends while a round is still unverified, the app writes the same lines, so a player whose opponent left first still has them. Run `python3 tools/compare_arena_desync.py <log> <log>` on both players' logs to see the first tick and the values that differ. Redirect each app's output to its own file to retain each report on one Mac.

Add `--desync` to the desktop checker to inject a participant health change on the guest. Both apps should report only the participant component at the first checkpoint, record the same recent inputs, and return to the menu (the scripted duel skips the lobby unless `--lobby` is given). Use `--final-desync` to inject the change on the finishing tick, after the last periodic hash has passed. The checker verifies that the inconsistent result never enables a rematch. The disc-backed tick checker also compares hashes across different local views and draw rates and checks that a one-tick input change alters the hash.

## Objective markers

The map loader reads the objective marker kind from parameter 0 of placement type `0x26`. The PS2 executable filters these records by scenario before creating an object. Arena and Team Arena use none of them. Capture the Flag creates its flags and bases from these records as touch objectives. Both King of the Hill modes use the hill marker's mesh bounds as their scoring zone. Uplink creates three dishes that change team when touched. Industrial Espionage creates two team terminals and activates one disc location at a time.

Demolition and Protection each activate their own target dish. GoldenEye Strike activates one placement for each key half and chooses a new placement when a half respawns.

## Open playtest issues

- **Falling death leaves the player on the death screen.** David fell off a cliff and stayed on the death screen. Verify that an environmental death respawns the player without awarding a point.
- **Collision on active objective props.** The stray flags, discs, and terminals in Arena were render-only placeholders. When implementing each objective mode, verify which active props act as touch triggers and which should block movement.

## Implementation milestones

### First playable milestone

One human plays a free-for-all match with mouse and keyboard against one bot in arena `07000023`. The match uses a single camera. Each credited elimination earns one point. The first participant to three points wins and can start another round. Three points keeps the first build quick to test.

### Starting point

- The Apple Silicon baseline passed 1,010 unit tests. The `nf_loader_check` run against the local `SLUS-20579` ISO loaded arena `07000023` successfully.
- The [map loader](../src/engine/resetmap.cpp) recognizes multiplayer arenas and calls `MP_Start` and `MP_PostLoad_Init`. The [game loop](../src/engine/game.cpp) calls `MP_Update`. The [solo arena code](../src/engine/solo_arena.cpp) implements the start, update, kill, and respawn flow for the training round.
- The [player code](../src/engine/player.cpp) already handles weapons, damage, and death. `MP_RegisterBulletHit` tracks the attacker when it recognizes the object as a match participant.
- The [camera code](../src/engine/view.cpp) uses the local player count. Keep that count at one and track the opponent as a separate match participant. The existing mouse, keyboard, camera, and rendering paths can then serve the human player.

### 0. Explore the arena alone

David confirmed that he could spawn and explore `07000023` in the Apple Silicon build. The first walkthrough started unarmed, which left weapon pickups stuck in inventory. The starter pistol now puts the normal weapon controls in reach. Scripted checks verified firing on all eight maps, plus picking up and firing a second weapon, switching, aiming, and reloading in Atlantis.

### 1. Make a round work with a stationary opponent

The stationary-opponent milestone verified spawns on all eight arenas. In Atlantis, scripted play confirmed normal pistol damage, one point per elimination, a respawn, and a round win at three points. Restart from the pause menu reset the score and spawned a fresh opponent.

1. Extend the existing development entry point in the [app](../src/app/app_main.cpp) and load the arena through the existing map flow. Validate the arena before activating the mode. Gate the new round logic on the explicit launch request, since ordinary `--level` loads can already set the multiplayer flag.
2. Inspect the arena's spawn markers and choose two distinct valid positions. Spawn the human through the existing player path. Use a stationary opponent as a test fixture and verify that a normal projectile can hit it and receive kill credit through the existing damage path.
3. Use the existing match hooks to start, update, and end the round. Award points once per confirmed elimination. Suicides and environmental deaths award zero points. Respawn a defeated participant on a simulation-tick delay that pauses with the game. End the round at three points and cancel any pending respawn.
4. Show both scores and the winner in a small development display. Wire replay and exit through the existing game flow. Starting a fresh round resets the score, timers, and participants.

**Exit criteria.** A scripted run loads the arena, fires a normal weapon, earns exactly one point for the kill, and observes the opponent respawn. A second run reaches three points, ends the match, and starts a fresh round.

### 2. Give the opponent basic bot behavior

The first armed opponent used the campaign character controller with each supported arena’s navigation graph and a P2K pistol. Both participants use the multiplayer damage rules and score on credited eliminations. Either side can win at three points. Scripted checks verified a ten-node route around cover, a Bond win with the starter pistol, and a player win using the debug launcher loadout. Restart reset a completed round and Quit returned to the main menu. The disc loaded 224 navigation nodes in Atlantis and zero in Ravine. On all seven supported arenas, a scripted check observed the bot fire, score an elimination, and the player respawn. A separate check verified movement in Ravine’s solo exploration session.

1. Validate the arena's navigation data and collision with a simple route and a blocked route. Reuse the existing [navigation](../src/engine/ainetwork.h) and [combat helpers](../src/engine/drone_combat.cpp) where they fit. Choose the bot representation after verifying that it can receive damage, get kill credit, and follow a route.
2. Start with one weapon and a small set of behaviors. The bot locates the human, moves along a valid route, aims, and fires when it has line of sight. Update the bot on simulation ticks and use the same scoring and respawn path as the stationary opponent.
3. Verify both participants can score and win. Play a complete round with mouse and keyboard, then replay and exit. For a stuck bot, capture its position and behavior state with the simulation tick so the problem is reproducible.

**Exit criteria.** The human can launch the arena, finish a round against a moving and shooting bot, see the result, and play another round in the same app session.

### First implementation checkpoint

Confirm how `07000023` loads, where the two participants can spawn, and how the existing damage path identifies the opponent. Use those results to select the smallest safe implementation for the stationary fixture before adding AI behavior.

## Verification

- Use disc-free tests for score attribution, duplicate death notifications, respawn timing, pause, victory for either participant, and cleanup on replay or exit.
- Run `nf_tests` and `python3 tools/check_platform.py`. Build and run the shared code in the headless configuration as a portability check.
- With the local ISO, use scripted input to launch the seven bot-supported maps with four bots and Ravine in exploration mode. Check the radar, scoring, and respawns through a round. From the completed round, confirm Restart and Quit with the player alive and dead. Play a manual round to check the controls.
- Run the full `nf_loader_check` and launch campaign level `07000001` after leaving the arena. Verify ordinary campaign play, saves, medals, and codename progress. Keep disc data and captures out of Git.

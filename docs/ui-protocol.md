# Companion UI protocol (Task 6)

The phone renders setup, shop, settings and fish-card pages from board state over
the existing BLE NUS link. The board's panel shows the tank only; this layer reads
the running state machines and applies actions back through the existing wallet /
setup / progression / settings APIs. No pixels, no new economy rules.

## Framing

Requests arrive on the NUS CMD characteristic as one line, `ui <verb> ...`, ASCII
tokens separated by a single space. Replies leave on the NUS OUT characteristic:

- snapshot: `UI|<which>|<json>\n` — `which` ∈ `setup | shop | settings | card | tank`
- error:    `UI|err|<code>\n`

JSON is compact, contains no floating point, and is at most **2048 bytes** per
response. Strings are UTF-8; only `"`, `\`, `\n`, `\r`, `\t` and control
characters are escaped. Multibyte text (a Chinese fish name) rides through as
UTF-8 bytes unchanged.

**Headroom and overflow.** The shop page is the largest snapshot: 1976 bytes
against the 2048-byte envelope (~72 bytes spare at the current catalogue). A
snapshot that would not fit is *never* clipped: the board replies `UI|err|big`
and emits no partial body. The App must not try to parse a clipped object; on
`big` it keeps the last good page and retries on the next refresh. If the
catalogue or the fish-card fields grow enough to break that headroom, the
envelope (or the page split) must be revisited rather than silently truncated.

Responses after `feed` / `clean` target the live tank: `UI|tank|{}`.

## Queries

| Command            | Reply `which` | Notes                          |
|--------------------|---------------|--------------------------------|
| `ui setup`         | `setup`       | first-run wizard mirror        |
| `ui shop`          | `shop`        | catalogue, wallet, fry offer   |
| `ui settings`      | `settings`    | toggles + version/board        |
| `ui card <slot>`   | `card`        | fish at slot; `<slot>` omitted → `0` |

## Actions

Every row below is enumerated from `ui_state_dispatch` in `common/ui_state.c`.
Numeric arguments are parsed strictly: a non-numeric or out-of-range operand
is `bad_arg`, a present-but-malformed operand is `bad_arg`, a missing required
operand is `bad_cmd`. On success the reply refreshes the page named in the
right column; a rejected action leaves the tank whole.

### Setup wizard verbs

| Command                              | Parameters & range                                  | Effect                                                       | Reply page | Error tokens              |
|--------------------------------------|-----------------------------------------------------|--------------------------------------------------------------|------------|---------------------------|
| `ui setup begin`                     | —                                                   | start the first-run wizard                                   | `setup`    | —                         |
| `ui setup begin place <id>`          | `id` 0..`SD_ITEM_COUNT-1` (13); a placeable decor  | open the decor-placement wizard for `id`; idempotent if in    | `setup`    | `bad_arg`                 |
| `ui setup begin rename <slot>`       | `slot` 0..`n_fish-1`                                | open the rename letter wheel for that fish                   | `setup`    | `bad_arg`                 |
| `ui setup begin critrename <k>`      | `k` 0..`CRIT_NAME_N-1` (5); critter name unlock owned | open the critter rename flow                              | `setup`    | `bad_arg`, `not_owned`    |
| `ui setup begin about <slot>`        | `slot` 0..`n_fish-1`                                | open the ABOUT (身世) page                                   | `setup`    | `bad_arg`                 |
| `ui setup begin evolve <slot>`       | `slot` 0..`n_fish-1`; fish home and `evo_ready`      | open the evolve platform                                     | `setup`    | `bad_arg`                 |
| `ui setup begin lab`                 | —                                                   | enter the Fish Lab creator; the lab unlock must be owned     | `setup`    | `not_owned`               |
| `ui setup back` / `ui setup next`    | —                                                   | previous / next wizard step                                  | `setup`    | `busy`                    |
| `ui setup pick <n>` / `ui setup color <n>` | `n` 0..`LOOK_N-1` (9)                          | pick body / color swatch `n`                                 | `setup`    | `busy`, `bad_arg`         |
| `ui setup name <text>` / `ui setup text <text>` | remainder of the line; ≤ `FISH_NAME_MAX` bytes | type text into the open name page; spaces and UTF-8 kept whole | `setup` | `busy`, `bad_arg`         |

### Shop and economy verbs

| Command                              | Parameters & range                                  | Effect                                                       | Reply page | Error tokens              |
|--------------------------------------|-----------------------------------------------------|--------------------------------------------------------------|------------|---------------------------|
| `ui buy <id>`                        | `id` 0..`SD_ITEM_COUNT-1` (13)                       | buy the catalogue row / next tier                            | `shop`     | `short`, `not_owned`       |
| `ui buy fry <k>`                     | `k` 0..`FRY_OFFER_N-1` (3)                         | buy the lucky-dip fry offer `k`                              | `shop`     | `bad_arg`, `not_owned`, `short`, `busy` |
| `ui buy lab`                         | —                                                   | buy the Fish Lab unlock (once per tank)                      | `shop`     | `not_owned`, `short`       |
| `ui buy breed`                       | —                                                   | buy the selective-breeding unlock (once per tank)            | `shop`     | `not_owned`, `short`       |
| `ui bg buy <id>`                     | `id` 0..`BG_N-1` (11); `BG_OPEN` (0) is free and refused | buy the background                                       | `shop`     | `bad_arg`, `short`, `not_owned` |
| `ui bg use <id>`                     | `id` 0..`BG_N-1` (11)                               | switch to an owned background                                 | `shop`     | `bad_arg`, `not_owned`    |
| `ui breed pair <a> <b>`               | `a`,`b` slots 0..`n_fish-1`, `a` ≠ `b`               | pair the two fish (`SD_PRICE_PAIR` paid); gate: both home, adult, unpaired, a free slot | `shop` | `bad_arg`, `not_owned`, `short` |
| `ui breed unpair`                     | —                                                   | break the current pair; the pairing fee is refunded          | `shop`     | `bad_arg`                 |
| `ui shop sell <id>`                  | `id` 0..`SD_ITEM_COUNT-1` (13); decor owned          | sell back an owned decor piece (20%)                         | `shop`     | `bad_arg`, `not_owned`    |
| `ui shop shelve <id>`                 | `id` 0..`SD_ITEM_COUNT-1` (13); a decor or critter in the water | shelf a decor piece or critter currently in the water        | `shop`     | `bad_arg`, `not_owned`    |
| `ui shop unshelve <id>`               | `id` 0..`SD_ITEM_COUNT-1` (13); a critter on the shelf | PUT BACK a shelved critter into the water (critter-only; a decor uses `setup begin place`) | `shop` | `bad_arg`, `not_owned`, `full` |
| `ui sell <slot>`                     | `slot` 0..`n_fish-1`; fish sellable                 | sell the fish at `slot`                                      | `card`     | `bad_arg`, `not_owned`    |

### Settings verbs

| Command                              | Parameters & range                                  | Effect                                                       | Reply page | Error tokens              |
|--------------------------------------|-----------------------------------------------------|--------------------------------------------------------------|------------|---------------------------|
| `ui set light <on\|off>`             | `on` / `off`                                        | manual lamp on / off                                         | `settings` | `bad_arg`                 |
| `ui set auto <on\|off>`              | `on` / `off`                                        | auto lamp schedule on / manual                                | `settings` | `bad_arg`                 |
| `ui set screen <normal\|turned>`     | `normal` / `turned`                                 | panel orientation flipped (no-op on SuperMini; see below)    | `settings` | `bad_arg`                 |
| `ui set orient <lock\|unlock>`        | `lock` / `unlock`                                   | rotation lock engaged / released                             | `settings` | `bad_arg`                 |
| `ui set autofeed <on\|off>`          | `on` / `off`                                        | auto feeding enabled / disabled                              | `settings` | `bad_arg`                 |
| `ui set trickle <on\|off>`           | `on` / `off`                                        | trickle feeding enabled / disabled                           | `settings` | `bad_arg`                 |
| `ui set idle <sec>`                  | `sec` `LIGHT_IDLE_MIN_S`..`LIGHT_IDLE_MAX_S` (5..1800) | idle lights-out timeout, seconds                            | `settings` | `bad_arg`                 |
| `ui set gfx <lvl>`                   | `lvl` `RENDER_GFX_LOW`..`RENDER_GFX_HIGH` (1..3)    | graphics quality level                                        | `settings` | `bad_arg`                 |
| `ui set vig <on\|off>`               | `on` / `off`                                        | vignette on / off                                             | `settings` | `bad_arg`                 |

### Tank verbs

| Command                                  | Effect                                          | Refreshes |
|------------------------------------------|-------------------------------------------------|-----------|
| `ui feed`                                 | drop pellets at tank centre                     | `tank`    |
| `ui clean`                                | wipe the algae film off the glass               | `tank`    |
| `ui touch <x> <y>`                        | tap the tank view at panel point, 0..239 each   | `tank`    |

### Remote finger verbs

These drive the phone-side synthetic finger through the same semantic core the
board's own panel port feeds. Coordinates are panel integers 0..239; a
non-numeric, missing or out-of-range pair replies `UI|err|bad_arg`.

| Command                    | Effect                                                                  | Refreshes |
|----------------------------|-------------------------------------------------------------------------|-----------|
| `ui press <x> <y>`         | finger down at the point; records the press-time snapshot              | `tank`    |
| `ui drag <x> <y>`          | move the held finger; the stroke streams to the engine each frame      | `tank`    |
| `ui release <x> <y>`       | classify the lift (hold / decor / feed-drag / tap) and end the finger  | `tank`    |
| `ui tap <x> <y>`           | one quick press + release through the full chain                        | `tank`    |
| `ui knock <x> <y>`         | straight water tap; cards, fish and critters are never hit-tested      | `tank`    |
| `ui card <x> <y>`          | card buttons only; see reply shape below                                 | `tank`    |
| `ui tool hand\|sponge\|scissors\|breed` | pick up / put back a tool; `breed` is the pairing tool     | `tank`    |

`ui drag` / `ui release` with no finger currently down are rejected
(`bad_arg`); an off-glass point likewise. While a card is open the drag stroke
never reaches the water.

While the pairing tool is in hand (`tool=3`), the finger verbs feed the breed
flow: `ui press` records the press stamp for the pair card's opening-tap guard,
and `ui release` / `ui tap` route the point through the breed branch (mark a
mate, open the PAIR card, PAIR / UNPAIR / CANCEL, or the chip DONE). The
`release` / `tap` reply reports `{"act":<code>}` with `code = TOUCH_UI_BREED`
when the flow answered the tap, `0` when nothing did.

While a setup page is active, the finger verbs route to `setup_touch()` (the same
rule as the real panel touch port): `press` / `drag` / `release` feed the
wizard's finger down / move / lift, `tap` is one quick press + release, and
`knock` is swallowed. Coordinates stay the 0..239 panel pair.

`ui card <x> <y>` routes the point to the card-button chain only. Reply:

- hit:   `{"hit":1,"act":<code>,"btn":"<name>"}` — `code` is one of the
  `TOUCH_UI_*` action codes in `common/touch_ui.h`; `btn` is the stable button
  symbol (`give` `tool` `next` `nav` `shelve` `name` `collect` `card` `coin` `breed`),
  omitted when the action carries no button identity
- spent: `{"hit":0,"r":"spent"}` — the press was eaten by the 0.2 s opening-tap
  double-tap guard (DEPORT / SHELVE / NAME)
- miss:  `{"hit":0,"r":"no_hit"}` — nothing answered

The finger verbs (`release` / `tap` / `knock`) reply `{"act":<code>}`, where
`code` is the resulting `TOUCH_UI_*` action (`0` = nothing acted). `press` /
`drag` are state verbs and reply with no action.

This operand count disambiguates from the snapshot query: `ui card <slot>`
(one integer) returns the fish-card snapshot; `ui card <x> <y>` (two integers)
runs the button verb.

A second `ui press` while a finger is already down **replaces** the held press:
the coordinates, snapshot and press stamp reset; it does not stack two fingers.

### Explicit light / startle verbs

The App owns the gesture grouping and sends these two settled verdicts; the
board executes them directly, with no local burst counting.

| Command               | Effect                                                            | Reply                  |
|-----------------------|-------------------------------------------------------------------|------------------------|
| `ui light`            | settle the manual lamp (the phone grouped the double tap)        | `{}` or `{"ignored":1}` |
| `ui startle <x> <y>`  | spook the school at the mapped panel point                        | `{}` or `{"ignored":1}` |

While a card is open (`sel >= 0`), a tool is in hand (`tool != 0`), or a setup
page is active, the glass belongs to that mode: both verbs are answered
`{"ignored":1}` with `UI_OK` (no error, no log spam) and the lamp and school are
left whole. This is the same card/tool/setup judgement the `ui tap` card branch
applies. Coordinates are parsed before the gate: a malformed `startle` still
replies `bad_arg`.

## EVT: live ui state line

Subscribers to the EVT characteristic receive, in addition to the existing
`sand-dollar` / `notice` lines, a compact mirror of the live touch state. The
line is emitted once when any field changes and then on a 1 s heartbeat while
unchanged; it is quiet otherwise:

```
{"t":"ui","sel":<int>,"tool":<int>,"modal":"<id>","pill":0|1,"lock":0|1,"night":0|1,"setup":[<page>,<slot>,<kbd>,<typed>,<kb_page>,<can_undo>,<st_axis>,<note_until_ms>],"octo":[<25 ints>],"breed":[<6 ints>]}\n
```

| Field   | Meaning                                                        |
|---------|----------------------------------------------------------------|
| `sel`   | open card: fish slot, visitor id, `RENDER_CARD_*`; `-1` none   |
| `tool`  | tool in hand: `0` hand, `1` sponge, `2` scissors, `3` breed (see note) |
| `modal` | current popup id, or `""`; only the GIVE modal maps to `"give"` today |
| `pill`  | battery pill up                                                |
| `lock`  | touch lock engaged                                             |
| `night` | night mode on                                                  |
| `setup` | the first-run wizard state as eight integers `[page, slot, kbd, typed, kb_page, can_undo, st_axis, note_until_ms]`, matching `setup_view_t` in `common/setup.h`. All eight are integers. `page = -1` means there is currently no wizard page to mirror; `slot` is the wizard's active name slot (0 while no page is up); the other fields mirror the keyboard mode, typed-over flag, letter page, undo availability, held stretch axis and the tank-clock deadline for the "SAME AS ITS BODY" note (`0` = off). |
| `octo`  | the octopus mirror as 25 integers appended after `setup`. The order is `[on, growth, x, y, floor, xlo, xhi, theta, t, mode, dir, inn, den_d, den_item, behind, lane, hide, camo, raise, find_up, squeeze, puff, droop, tuck, blink]`. Positions/angles `x/y/floor/xlo/xhi/theta/t` are scaled ×10; `inn/den_d/camo/raise/squeeze/puff/droop/tuck/blink` are ×100; `on`/`behind`/`lane`/`hide`/`find_up` are 0/1; `mode` is `0` rest, `1` crawl, `2` gather, `3` jet; `dir` is `-1`/`+1`; `den_item` is `-1` when none. The array is always present (all zeros while the board body is off); an older phone ignoring it keeps reading the fields above it unchanged. |
| `breed` | the breeding tool's glass state as 6 integers appended after `octo`: `[on, set, a, pa, pb, say]`. `on`/`set`/`say` are 0/1; `a`/`pa`/`pb` are the paired fish uids carried as `int` two's-complement bits (large uids read negative; parse as unsigned). The array is always present (all zeros while the breeding flow is off); an older firmware omits the field, which the App treats as all zeros. |

The `setup` and `octo` arrays ride the same emission rule as the other fields: the line is
sent once the wizard or octopus state changes and then on the 1 s heartbeat while
unchanged; it is quiet otherwise.

`tool=3` (`TOOL_BREED`) is the pairing tool: it is reachable through the
`ui tool breed` verb, and a tap on the glass marks a mate, opens the PAIR card
or answers its buttons through the breed flow. The EVT line mirrors the engine
enum transparently rather than normalizing it; the App should treat an unknown
tool value as "other tool" and must not assume 0..2.

**Known gap (not this round):** a tap on a fish card's body or a critter's NAME
sets an internal milestones intent, but it is **not** carried up to the App —
neither an EVT field nor a verb reply. The milestones page itself is out of
scope for the tank main screen this round; the intent bit is cleared on reset.

### `set` keys and values

| `key`      | `value`            | Effect                         |
|------------|--------------------|--------------------------------|
| `light`    | `on` / `off`       | lamp lit / off (manual override) |
| `auto`     | `on` / `off`       | auto lamp schedule on / manual |
| `screen`   | `normal` / `turned` | panel orientation flipped      |
| `orient`   | `lock` / `unlock`  | rotation lock                  |
| `autofeed` | `on` / `off`      | auto feeding enabled / disabled |
| `trickle` | `on` / `off`      | trickle feeding enabled / disabled |
| `idle`     | `5`..`1800`        | idle lights-out timeout, seconds |
| `gfx`      | `1` / `2` / `3`   | graphics quality level (LOW / MEDIUM / HIGH) |
| `vig`      | `on` / `off`       | vignette on / off              |

The `screen` toggle only exists on the worn-tank hardware: `tank_screen_set`
masks with `TANK_WORN`, so on the SuperMini companion build it is a no-op and
`screen_turned` reads `false`; the App should not offer a working flipped
toggle there. Light and auto changes go through the tank's own light setters,
the same owner the panel uses.

`ui touch <x> <y>` delivers a tap from the phone's 448 x 448 tank view. The
coordinates are panel integers 0..239 (the view maps 448 world to 240 panel,
origin top-left, y offset 0). The board maps the panel point to world space and
performs one synthetic press, held a single frame and released; there is no
hold or drag gesture over the link. A non-numeric or out-of-range coordinate
replies `UI|err|bad_arg`.

## Error codes

Reply `UI|err|<token>`. A rejected action leaves the tank whole: it never
half-applies and never crashes.

| Token        | Code | Meaning                                              |
|--------------|------|------------------------------------------------------|
| `bad_cmd`    | 1    | unknown command, or a required argument missing (e.g. `ui set` with no key) |
| `bad_arg`    | 2    | bad slot, catalogue id, setting key or value; a non-numeric or out-of-range numeric argument |
| `short`      | 3    | not enough sand dollars                              |
| `not_owned`  | 4    | nothing sellable in that slot / already owned        |
| `busy`       | 5    | no setup flow up for that wizard action              |
| `big`        | 6    | the snapshot did not fit the 2 KB envelope; no body was emitted |
| `full`       | 7    | the water is at the critter cap (`CRIT_CAP`); a PUT BACK was refused, the critter stays on the shelf |

Numeric arguments are parsed strictly: `buy xyz` is `bad_arg`, not a buy of
item 0. A missing required argument (the command is present but its operand is
absent) is `bad_cmd`; a present operand that is malformed is `bad_arg`.

## Page: `setup`

| Key       | Type    | Meaning                                            |
|-----------|---------|----------------------------------------------------|
| `pending` | bool    | a first-run wizard is owed                         |
| `active`  | bool    | a wizard flow is up right now                      |
| `page`    | int     | setup page id (`SETUP_PG_*` in `common/setup.h`), `-1` when none |
| `flow`    | string  | wizard stage: `welcome` `body` `fins` `color` `name` `bubbles` `care` `born` `family` `place` `rename` `about` `lab` `evolve` `""` |
| `fish`    | int     | wizard flow's fish slot, `-1`                      |
| `newborn` | int     | newborn fish slot, `-1`                             |
| `name`    | string  | the flow fish's current name (UTF-8)                |
| `slot`    | int     | the rename/name page's cursor slot, 0 while no page is up |

Fish names are bounded by `FISH_NAME_MAX` (7 bytes) on the board. The bytes are
UTF-8, copied whole: a codepoint that would not fit is left out rather than
split, so two CJK characters (6 bytes) fit, but a fourth CJK character does not.
ASCII letters are stored lowercase, as before. The NUS command line is 256 bytes
(`firmware/main/ble_bridge.c`): a very long name sent over the line can be cut
before it reaches the wizard, so the App should enforce the 7-byte name limit
itself rather than rely on the line to hold it.

## Page: `shop`

| Key                       | Type    | Meaning                                        |
|---------------------------|---------|------------------------------------------------|
| `balance`                 | int     | sand dollar balance                            |
| `earned`                  | int     | lifetime sand dollars earned                   |
| `items[]`                 | array   | one row per catalogue item (`SD_ITEM_COUNT`)   |
| `items[].id`              | int     | catalogue index, argument to `buy <id>`        |
| `items[].name`            | string  | display name                                   |
| `items[].words`           | string  | one-line tagline                               |
| `items[].price`           | int     | base price                                     |
| `items[].owned`           | bool    | unlocked already                               |
| `items[].stage`           | int     | current tier index (0-based)                   |
| `items[].stages`          | int     | tier count                                     |
| `items[].next_price`      | int     | next tier / repurchase price; `0` when none    |
| `breed.owned`             | bool    | breeding unlock owned                          |
| `breed.price`             | int     | breeding unlock price                          |
| `lab.owned`               | bool    | lab unlock owned                               |
| `lab.price`               | int     | lab unlock price                               |
| `fry.for_sale`            | bool    | a fry offer is on sale now                     |
| `fry.left`                | int     | unsold offers left                             |
| `fry.price`               | int     | fry price                                      |
| `fry.offers[].k`          | int     | offer slot                                     |
| `fry.offers[].sold`        | bool    | already bought                                 |
| `fry.offers[].body`        | uint    | look body color (hex int)                      |
| `fry.offers[].accent`     | uint    | look accent color (hex int)                    |

## Page: `settings`

| Key             | Type    | Meaning                                  |
|-----------------|---------|------------------------------------------|
| `light_on`      | bool    | lamp lit right now                       |
| `light_auto`    | bool    | auto lamp schedule on                     |
| `light_idle_s`  | int     | idle lamp timeout, seconds               |
| `idle`          | int     | idle lamp timeout, seconds (mirror of `light_idle_s`) |
| `gfx`           | int     | graphics quality level 1..3              |
| `vig`           | bool    | vignette on (`false` = off)              |
| `screen_turned` | bool    | panel orientation flipped                |
| `orient_lock`   | bool    | rotation locked                          |
| `autofeed_off`  | bool    | auto feeding disabled                     |
| `trickle_off`   | bool    | trickle feeding disabled                  |
| `bg`            | int     | background id                             |
| `version`       | string  | firmware version                         |
| `board`         | string  | board hardware id                        |

## Page: `card`

| Key             | Type    | Meaning                                        |
|-----------------|---------|------------------------------------------------|
| `valid`         | bool    | the slot holds a live fish                     |
| `slot`          | int     | requested slot                                 |
| `name`          | string  | fish name (UTF-8)                              |
| `stage`         | string  | `fry` `juv` `adult` `elder`                    |
| `stage_i`       | int     | stage index                                    |
| `hunger`        | int 0–10 | drive                                          |
| `energy`        | int 0–10 | drive                                          |
| `stress`        | int 0–10 | drive                                          |
| `curiosity`     | int 0–10 | drive                                          |
| `trust`         | int 0–10 | drive                                          |
| `bold`          | int 0–10 | personality (0–1 scaled to 0–10)                |
| `sociable`      | int 0–10 | personality (0–1 scaled to 0–10)                |
| `age_s`         | int     | age, seconds                                   |
| `size`          | int     | size, hundredths (`size * 100`)                |
| `color`         | uint    | look body color (hex int)                       |
| `fin`           | uint    | look fin color (hex int)                        |
| `accent`        | uint    | look accent color (hex int)                     |
| `eaten`         | int     | lifetime eaten count                            |
| `eaten_player`  | int     | lifetime player-fed count                       |
| `evo`           | int     | evolution part id                               |
| `evo_ready`     | bool    | ready to evolve                                 |
| `sellable`      | bool    | can be sold now                                 |
| `value`         | int     | sale price                                      |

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

Responses after `feed` / `clean` target the live tank: `UI|tank|{}`.

## Queries

| Command            | Reply `which` | Notes                          |
|--------------------|---------------|--------------------------------|
| `ui setup`         | `setup`       | first-run wizard mirror        |
| `ui shop`          | `shop`        | catalogue, wallet, fry offer   |
| `ui settings`      | `settings`    | toggles + version/board        |
| `ui card <slot>`   | `card`        | fish at slot; `<slot>` omitted → `0` |

## Actions

| Command                                  | Effect                                          | Refreshes |
|------------------------------------------|-------------------------------------------------|-----------|
| `ui setup begin`                         | start the first-run wizard                      | `setup`   |
| `ui setup back`                          | wizard: previous step                           | `setup`   |
| `ui setup next`                           | wizard: next step                               | `setup`   |
| `ui setup pick <n>`                       | wizard: pick swatch index `n`                  | `setup`   |
| `ui setup color <n>`                      | wizard: pick color swatch index `n`             | `setup`   |
| `ui setup name <text>`                    | wizard: type the fish name; remainder of line  | `setup`   |
| `ui buy <id>`                             | buy catalogue item `id`                         | `shop`    |
| `ui set <key> <value>`                    | toggle a setting (keys below)                   | `settings`|
| `ui sell <slot>`                          | sell the fish at `slot`                         | `card`    |
| `ui feed`                                 | drop pellets at tank centre                     | `tank`    |
| `ui clean`                                | wipe the algae film off the glass               | `tank`    |

### `set` keys and values

| `key`      | `value`            | Effect                         |
|------------|--------------------|--------------------------------|
| `light`    | `on` / `off`       | lamp lit / off                 |
| `auto`     | `on` / `off`       | auto lamp schedule             |
| `screen`   | `normal` / `turned` | panel orientation flipped       |
| `orient`   | `lock` / `unlock`  | rotation lock                  |
| `autofeed` | `on` / `off`      | auto feeding enabled / disabled |
| `trickle` | `on` / `off`      | trickle feeding enabled / disabled |

## Error codes

Reply `UI|err|<token>`. A rejected action leaves the tank whole: it never
half-applies and never crashes.

| Token        | Code | Meaning                                              |
|--------------|------|------------------------------------------------------|
| `bad_cmd`    | 1    | unknown command, or a required argument missing      |
| `bad_arg`    | 2    | bad slot, catalogue id, setting key or value          |
| `short`      | 3    | not enough sand dollars                              |
| `not_owned`  | 4    | nothing sellable in that slot / already owned        |
| `busy`       | 5    | no setup flow up for that wizard action              |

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

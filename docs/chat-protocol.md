# Board-direct chat protocol (Task 13c)

The tank answers a chat turn from its own radio when the RAM gate allows, and
says so plainly when it does. This is the wire contract between the companion
App and the board firmware; it rides the existing BLE NUS link beside the
`UI|` console and the `WIFI|` wifi console.

## Requests (NUS CMD line)

One line per request, ASCII verb first:

| Verb | Argument | Purpose |
|------|----------|---------|
| `llm url <http-url>` | the OpenAI-compatible endpoint | store the endpoint URL |
| `llm key <key>` | the API key | store the secret key (never echoed back) |
| `llm model <name>` | the model id | store the model name |
| `llm show` | — | report the stored url / model / key presence |
| `chat <text>` | the user message | run one chat turn |

Only a lowercase `http://` LAN endpoint is accepted. An `https://` endpoint
(upper or lower case) is refused at chat time as `tls-budget`: this board's TLS
budget is not sized for a remote LLM. Any other scheme (`ftp://`, …) or a bare
host without a scheme is refused `bad-args`; the scheme check is not a
prefix-only match for lowercase `https://`.

## Replies (NUS OUT line)

The App finds a reply by the `CHAT|` prefix anywhere in a teed line.

- `CHAT|say|<chunk>` — one piece of the answer. Repeated until the answer is
  out. Each payload is at most **180 bytes**, cut on a UTF-8 codepoint boundary
  (never inside a multibyte character). The App reassembles `say` payloads in
  order to recover the full answer.
- `CHAT|cmd|<json>` — terminal, the narrow command shape below.
- `CHAT|err|<reason>` — terminal failure.
- `CHAT|done` — terminal after one or more `say` chunks.

**Exactly one terminal per `chat` turn.** A turn ends in either one `say`-run
plus `CHAT|done`, or one `CHAT|cmd|<json>`, or one `CHAT|err|<reason>`. There
are never two terminals and never zero.

### Failure reasons

| Reason | When |
|--------|------|
| `low-memory` | the internal free heap is under the 20 KB gate before the request is built |
| `no-wifi` | no radio, or no connected IP and no saved network to join |
| `tls-budget` | the stored URL is `https://` (any letter case) |
| `timeout` | the transport hung / timed out with no HTTP status |
| `bad-args` | empty `chat` text, unknown `llm` subverb, or no endpoint URL stored |
| `busy` | a second `chat` arrives while one turn is still in flight |
| `http-<code>` | a non-2xx HTTP status (e.g. `http-401`) |

## Settings report

`llm show` answers exactly one line:

```
LLM|show|url=<u>|model=<m>|key=<yes|no>
```

`<yes|no>` says whether a key is stored. The key **value** never appears in the
show line, any reply line, or any log. It lives in NVS under the `llm`
namespace; on the device it is copied into the `Authorization: Bearer …`
header only inside the LLM worker task.

## Narrow command shape

The only reply that can act on the tank is `CHAT|cmd|<json>`. It is emitted
**only** when the model's whole answer is a JSON object with one non-empty
string field `cmd`, and the leading verb of that string is in the tiny
allowlist: `feed`, `tap`, `light`, `name`, `say`. Emitted form:

```
CHAT|cmd|{"cmd":"feed 3"}
```

Anything else — a free-form sentence, a verb outside the allowlist, any other
JSON shape — is spoken back through `say`/`done`, never acted on. There is no
command language: the allowlist is closed, and the director re-validates the
verb family on its own side before running it.

## Storage

- `url`, `model`: plain NVS strings in namespace `llm`.
- `key`: NVS string in namespace `llm`; secret, never logged or echoed.
- One in-flight turn at a time; a second `chat` is refused `busy`.

## Build split

The chat code compiles only in the radio build (`CONFIG_POCKET_TANK_WIFI`). The
stub (`PT_SM_WIFI=0`) / hosted build links a stub: a recognized `llm url|key|model|show`
or a non-empty `chat` answers `CHAT|err|no-wifi`, and an unknown `llm` subverb or
empty `chat` text answers `CHAT|err|bad-args` — same classification as the core,
never silence, never a link into the radio or HTTP code.

## Known interaction: shared radio console

The chat turn and the `WIFI|` wifi console both drive the same radio port; the
wifi console's `connect_start` overwrites the port operation unconditionally. A
concurrent scan or join from the wifi console can preempt an in-flight chat
turn, or strand one so it reports `no-wifi` on its next poll. The tank task
never blocks, so this is a race that can drop or strand a turn — not a wedge —
but a chat turn must not assume exclusive ownership of the radio between
`chat` and its terminal reply.

## Untested on hardware

The HTTP exchange, the NVS persistence, the worker scheduling and the real heap
gate are exercised against a faked seam on the host; they have not been run on
silicon. The 20 KB internal-free gate is the on-paper expectation from the Wi-Fi
RAM budget; the real free-heap number must be measured on a flashed board before
the gate can be trusted to pass.

Still silicon-unknown, kept on the flag list:

- Worker stack headroom: the LLM worker runs an 8 KB stack and pulls a 4 KB
  `resp` buffer on that stack (plus a 1 KB extracted `content` buffer); the
  remaining headroom has not been measured on silicon.
- The 1024 B extracted-content cap (and the 4096 B transport response cap) are
  on-paper limits; real long answers may truncate and have not been tested.

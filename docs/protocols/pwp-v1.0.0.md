# Pumpkin Wire Protocol (PWP) v1.0.0

| Field | Value |
|---|---|
| Protocol | PWP (Pumpkin Wire Protocol) |
| Version | 1.0.0 |
| Status | Current. The server speaks the text encoding only. |
| Default port | 7379 (TCP) |
| Source of truth | `src/services/pump-srv-pwp/` (encoding), `src/services/pump-srv-cde/CDE_Dispatcher.cpp` (request rules), `src/applications/pump-app-pdo/PDO_Orchestrator.cpp` (line handling) |

This document says which requests a client may send, which reply each one gets, and how both look on the wire. If this document and the code disagree, the code is right and this document has a bug.

## 1. Versioning and file naming

Protocol specs live in `docs/protocols/` and are named `<protocol>-v<MAJOR>.<MINOR>.<PATCH>.md`, all lowercase (for example `pwp-v1.0.0.md`, later `pbwp-v1.0.0.md`).

| Part | Bump it when | Example |
|---|---|---|
| MAJOR | An existing client could break: a request is removed or renamed, its arguments or its reply change. | `SET` stops accepting several pairs (moved to `MSET`) |
| MINOR | Something is added and every existing client keeps working. | A new `MDEL` request |
| PATCH | Only the document changes: wording, examples, corrections. | Fixing a typo in a reply table |

A new version is a new file. Older files stay, so a reader can see what an older client expected. Each file ends with a change log.

## 2. Transport

- PWP runs over one TCP connection per client. The server listens on port 7379 by default.
- The client sends requests; the server sends exactly one reply per request.
- Replies come back in the same order as the requests. A client may send several requests before reading (pipelining), but must keep reading, or the server stops reading from it once 256 KB of replies are waiting.
- There is no encryption in v1.0.0. TLS is planned as a separate transport layer and will not change this document.

## 3. Text encoding

### 3.1 Requests

```
<NAME> [<arg> <arg> ...]\n
```

- One request per line. A line ends with `\n`; a `\r` before it is removed, so `\r\n` also works.
- The request name is case-insensitive (`get`, `Get` and `GET` are the same). Arguments, including keys, are case-sensitive.
- Words are separated by spaces, tabs or `\r`. Extra separators between words and at either end of the line are ignored.
- Arguments can't contain spaces, tabs, `\r` or `\n`, and can't be empty. There is no quoting or escaping in v1.0.0.
- A line that is empty or only whitespace is ignored and gets no reply.
- A key may be at most 64 KiB (`PWP_MAX_KEY_SIZE`). A whole line may be at most 64 KiB (`PWP_MAX_LINE_LENGTH`), so in practice the line limit is reached first.

### 3.2 Replies

| Reply | Wire form | Meaning |
|---|---|---|
| OK | `OK\n` | The request succeeded and has nothing to return. |
| PONG | `PONG\n` | Answer to `PING`. |
| VALUE | `VALUE <value>\n` | The value that was asked for. Everything after the first space is the value. |
| NIL | `NIL\n` | The key doesn't exist. |
| INT | `INT <n>\n` | A signed 64-bit decimal integer. |
| ERR | `ERR <message>\n` | The request was rejected. The text form carries a message only, no status code. |

Replies are written by the server only, always in exactly these forms: one space after the reply name, no leading or trailing spaces. A client should treat any other line as a broken stream and close the connection (the Pumpkin client returns `-P_EINVARG` from parsing and closes).

## 4. Requests

### 4.1 Summary

| Request | Arguments | Success reply | Notes |
|---|---|---|---|
| `PING` | none | `PONG` | Checks that the server is alive. |
| `SET k v [k v ...]` | one or more key/value pairs | `OK` | Stores every pair; an existing key is overwritten. |
| `GET k` | exactly one key | `VALUE <v>` or `NIL` | `NIL` if the key doesn't exist. |
| `DEL k` | exactly one key | `INT 1` or `INT 0` | `INT 1` if the key existed and was removed, `INT 0` if it wasn't there. A missing key is not an error. |

### 4.2 PING

```
> PING
< PONG
```

`PING` with any argument is rejected: `ERR PING takes no arguments`.

### 4.3 SET

```
> SET name pumpkin
< OK
> SET a 1 b 2
< OK
```

- An odd number of arguments, or none, is rejected: `ERR SET takes key value pairs`.
- Several pairs are allowed in v1.0.0. This is planned to move to a separate `MSET` request, with `SET` taking exactly one pair (a MAJOR change, v2.0.0).

### 4.4 GET

```
> GET name
< VALUE pumpkin
> GET missing
< NIL
```

Zero or several arguments are rejected: `ERR GET takes exactly one argument`.

### 4.5 DEL

```
> DEL name
< INT 1
> DEL name
< INT 0
```

- Zero or several arguments are rejected: `ERR DEL takes exactly one argument`.
- The `INT` value is the number of keys removed, so for a single key it is always 0 or 1.
- Deleting several keys in one request is planned as a separate `MDEL` request (a MINOR change). `DEL` stays single-key.

## 5. Errors

Every error is a single `ERR <message>` line, in the position of the reply the request would have had.

| Cause | Message | Connection |
|---|---|---|
| Unknown request name | `Unknown request: '<NAME>'` (name in uppercase) | stays open |
| Wrong number of arguments | see each request in section 4 | stays open |
| Key longer than 64 KiB | `key too long` | stays open |
| More than 64 KiB arrive with no `\n` | `line too long` | closed by the server after the reply is sent |

Known gap: a complete line longer than 64 KiB that arrives in one piece is not rejected by length today; it is parsed normally (GitHub issue #20).

## 6. Example session

```
> PING
< PONG
> SET name Alice
< OK
> GET name
< VALUE Alice
> DEL name
< INT 1
> GET name
< NIL
> FOO
< ERR Unknown request: 'FOO'
```

## 7. Binary encoding (defined, not yet served)

PWP messages can also travel inside PBWP frames: the frame's 12-byte header carries the request or reply type in its type byte, and the PWP payload follows. The encoder and decoder exist in `PWP_Codec`, but the server does not accept frames yet, so clients must use the text encoding for v1.0.0. The frame layout is documented in `src/middlewares/pump-mid-pbwp/PBWP_Message.hpp` and the payload layout in `src/services/pump-srv-pwp/PWP_Message.hpp`; both will move into their own spec when the server serves them.

Type codes, fixed once assigned (never renumbered, only added):

| Request | Code | | Reply | Code |
|---|---|---|---|---|
| `PING` | `0x01` | | `OK` | `0x00` |
| `GET` | `0x02` | | `VALUE` | `0x01` |
| `SET` | `0x03` | | `NIL` | `0x02` |
| `DEL` | `0x04` | | `INT` | `0x03` |
| | | | `ERR` | `0x04` |
| | | | `PONG` | `0x05` |

Code `0x00` is reserved as "invalid" for requests. Unlike the text form, a binary `ERR` reply carries the numeric status code (`P_E*`) before its message.

## 8. Change log

| Version | Date | Change |
|---|---|---|
| 1.0.0 | 2026-12-12 | First written spec, describing the text protocol as implemented on `feat/tcp-client`. |

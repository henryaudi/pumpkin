# Pumpkin Binary Wire Protocol (PBWP) v1.0.0

| Field | Value |
|---|---|
| Protocol | PBWP (Pumpkin Binary Wire Protocol) |
| Version | 1.0.0 (version byte on the wire: `1`) |
| Status | Defined and unit-tested. **Not yet served:** the server (PDO) speaks the text protocol only, see `pwp-v1.0.0.md`. |
| Default port | 7379 (TCP), shared with the text protocol |
| Source of truth | `src/middlewares/pump-mid-pbwp/` (framing), `src/services/pump-srv-pwp/PWP_Message.hpp` and `PWP_Codec.cpp` (payloads) |

PBWP is the binary framing for Pumpkin. It cuts a byte stream into frames: each frame has a fixed 12-byte header followed by a payload of known length. PBWP itself does not know what the payload means; the PWP messages (`PING`, `GET`, `SET`, `DEL` and their replies) define that, and section 5 describes how they are laid out inside a frame.

If this document and the code disagree, the code is right and this document has a bug.

## 1. Versioning and file naming

Protocol specs live in `docs/protocols/` and are named `<protocol>-v<MAJOR>.<MINOR>.<PATCH>.md`, all lowercase.

| Part | Bump it when | Example |
|---|---|---|
| MAJOR | An existing peer could break: the header layout changes, a field changes meaning, a payload layout changes. Also bumps the version byte on the wire. | A 16-byte header |
| MINOR | Something is added and existing peers keep working: a new type code, a newly allowed flag. | A new `MDEL` type code |
| PATCH | Only the document changes. | Fixing an example |

A new version is a new file; older files stay. The version byte in the header (section 3) carries only MAJOR: a v1.x peer sends `1`.

## 2. Transport

- One TCP connection per client. The client sends request frames; the server answers each with exactly one reply frame.
- Every reply carries the request id of the request it answers (section 3). Replies currently come back in request order, so a client may send several requests before reading (pipelining).
- There is no encryption in v1.0.0. PBWP is framing only; TLS is planned as a separate transport layer below it.

## 3. Frame layout

All multi-byte integers are **little-endian**.

```
 Byte:   0        1         2        3        4 .. 7              8 .. 11
       +--------+---------+--------+--------+-------------------+-------------------+
       | Magic  | Version | Type   | Flags  | Request id        | Payload length    |
       | 0xB1   | 0x01    | u8     | u8     | u32               | u32               |
       +--------+---------+--------+--------+-------------------+-------------------+
       | Payload: exactly <payload length> bytes, starting at byte 12               |
       +----------------------------------------------------------------------------+
```

| Field | Size | Value |
|---|---|---|
| Magic | 1 byte | Always `0xB1`. Larger than every type code, so a frame can never be mistaken for text and a stray type byte can never look like a frame start. |
| Version | 1 byte | `1` for every v1.x frame. |
| Type | 1 byte | Request opcode or reply type, defined by PWP (section 5.1). PBWP does not check it. |
| Flags | 1 byte | Must be `0` in v1 (section 3.1). |
| Request id | 4 bytes | Chosen by the client. The server copies it unchanged into the reply, so the client can match replies to requests. Any value is allowed, including 0. |
| Payload length | 4 bytes | Number of payload bytes after the header. 0 is allowed. At most 16 MiB (`16 * 1024 * 1024`). |

Header size is 12 bytes (`PBWP_HEADER_SIZE`), so a frame is 12 to 12 + 16 MiB bytes long.

### 3.1 Flags

| Bit | Name | v1 meaning |
|---|---|---|
| 0 | `PBWP_FLAG_MORE` | Reserved for messages split over several frames. Must be 0. |
| 1–7 | — | Reserved. Must be 0. |

In v1 any frame with a non-zero flags byte is rejected. Allowing `PBWP_FLAG_MORE` is planned for streaming large requests and replies, and will be a MINOR version.

## 4. Receiving frames

A receiver checks every frame in this order before looking at its payload:

| # | Check | If it fails |
|---|---|---|
| 1 | At least 12 bytes have arrived | Wait for more bytes |
| 2 | Magic is `0xB1` and version is `1` | Broken stream |
| 3 | Flags byte is `0` | Broken stream |
| 4 | Payload length is at most 16 MiB | Broken stream |
| 5 | All 12 + payload length bytes have arrived | Wait for more bytes |

Once a frame is complete, the receiver handles it, removes exactly 12 + payload length bytes from its buffer, and checks the next frame. One read from the socket may hold part of a frame, exactly one frame, or several frames.

"Broken stream" means the receiver can no longer find frame boundaries, so it closes the connection. There is no way to resynchronise inside a connection.

## 5. PWP messages inside frames

### 5.1 Type codes

Codes are fixed once assigned: never renumbered, only added.

| Request | Code | | Reply | Code |
|---|---|---|---|---|
| (invalid) | `0x00` | | `OK` | `0x00` |
| `PING` | `0x01` | | `VALUE` | `0x01` |
| `GET` | `0x02` | | `NIL` | `0x02` |
| `SET` | `0x03` | | `INTEGER` | `0x03` |
| `DEL` | `0x04` | | `ERROR` | `0x04` |
| | | | `PONG` | `0x05` |

Requests and replies use separate code tables: the direction tells them apart (client → server is always a request).

### 5.2 Request payload

```
+-----------+------------+-----------------+------------+-----------------+-----
| Arg count | Arg 1 len  | Arg 1 bytes     | Arg 2 len  | Arg 2 bytes     | ...
| u16       | u32        | Arg 1 len bytes | u32        | Arg 2 len bytes |
+-----------+------------+-----------------+------------+-----------------+-----
```

- The argument count is always present, even when it is 0 (`PING`), so a request payload is at least 2 bytes.
- Each argument is a 4-byte length followed by that many bytes. Arguments are raw bytes: unlike the text protocol, they may contain spaces, newlines or any other byte, and may be empty.
- The arguments must fill the payload exactly. A payload with bytes left over, or an argument whose length runs past the end, is a broken stream.

Argument rules per request are the same as in the text protocol:

| Request | Arguments | Success reply |
|---|---|---|
| `PING` | none | `PONG` |
| `GET` | exactly one key | `VALUE` or `NIL` |
| `SET` | one or more key/value pairs | `OK` |
| `DEL` | exactly one key | `INTEGER` (1 if removed, 0 if the key wasn't there) |

A key may be at most 64 KiB (`PWP_MAX_KEY_SIZE`). A request that is a valid frame but breaks these rules (unknown opcode, wrong argument count, key too long) is **not** a broken stream: the server answers with an `ERROR` reply and keeps the connection open.

### 5.3 Reply payload

| Reply | Payload | Payload length |
|---|---|---|
| `OK`, `NIL`, `PONG` | empty | must be 0 |
| `VALUE` | the value bytes, as stored | length of the value |
| `INTEGER` | signed 64-bit integer, little-endian | must be 8 |
| `ERROR` | 1-byte status code, then the message text (not NUL-terminated) | at least 1 |

A reply whose payload doesn't match its type (for example an `OK` with payload bytes, or an `INTEGER` that isn't 8 bytes) is a broken stream, as is an unknown reply type.

### 5.4 Status codes in `ERROR` replies

The status byte is a Pumpkin status code (`P_E*`, from `common/stat/status.hpp`), sent as a positive number. Today the server sends only one:

| Code | Name | Sent when |
|---|---|---|
| 3 | `P_EINVARG` | Unknown opcode, wrong number of arguments, key too long |

Clients must accept any code, since new ones may be added in a MINOR version. Codes are listed in `common/stat/status.hpp` (1 = `P_EIO` through 12 = `P_ECLOSED`).

The text protocol has no place for this byte, so text clients always see a generic error; binary clients get the exact code.

## 6. Examples

All bytes in hex. `|` separates fields for readability only.

**`SET a 1`, request id 7** (24 bytes):

```
B1 01 03 00 | 07 00 00 00 | 0C 00 00 00 | 02 00 | 01 00 00 00 61 | 01 00 00 00 31
magic ver SET flags | id 7 | payload 12  | argc 2 | key "a"        | value "1"
```

Reply `OK` (12 bytes, empty payload):

```
B1 01 00 00 | 07 00 00 00 | 00 00 00 00
```

**`PING`, request id 1** (14 bytes; the argument count is still sent):

```
B1 01 01 00 | 01 00 00 00 | 02 00 00 00 | 00 00
```

Reply `PONG`:

```
B1 01 05 00 | 01 00 00 00 | 00 00 00 00
```

**`DEL a`, request id 9**, key existed. Reply `INTEGER 1` (20 bytes):

```
B1 01 03 00 | 09 00 00 00 | 08 00 00 00 | 01 00 00 00 00 00 00 00
```

**Error `P_EINVARG` with message "bad", request id 4** (16 bytes):

```
B1 01 04 00 | 04 00 00 00 | 04 00 00 00 | 03     | 62 61 64
                                         | status | message "bad"
```

## 7. Known limits and planned changes

- **Not served yet.** The server reads every connection as text today, so a binary frame gets a text `ERR` reply, or the connection is closed as "line too long". Wiring PBWP into PDO is planned after the client and console work.
- **Buffer mismatch.** A frame may carry up to 16 MiB, but the server and client network buffers are 1 MB, so a frame over about 1 MB can never be received in full. The planned fix is streaming with `PBWP_FLAG_MORE`, keeping each frame smaller than the buffer.
- **Text and binary on one port.** The magic byte `0xB1` is not ASCII, so it never starts a valid text request, and the server can tell the two apart from the first byte of a connection. This detection is not implemented yet.
- **Planned requests.** `MSET`, `MGET` and `MDEL` (several keys per request) will get new type codes; `SET` will then take exactly one pair. See `pwp-v1.0.0.md`.

## 8. Change log

| Version | Date | Change |
|---|---|---|
| 1.0.0 | 2026-12-12 | First written spec, describing the framing and PWP payloads as implemented on `feat/tcp-client`. |

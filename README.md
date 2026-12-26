# Pumpkin

A simple, scalable in-memory key-value store in C++20, built step by step towards a multicore,
persistent design.

> **Status: early development.** Pumpkin currently handles requests on a single thread, with an
> in-memory store that can be saved to disk. Snapshots and multicore execution are planned.

## Features

- **Requests:** `PING`, `SET key value [key value ...]`, `GET key`, `DEL key`
- **Text protocol** for debugging: one request per line, usable with `nc`
- **Binary protocol (PBWP v1)** codec: length-prefixed frames, binary-safe keys and values,
  request ids, pipelining (server integration in progress)
- **Persistence** (optional): changes are logged to disk and restored on restart
- **`pumpkin-cli`**: interactive or one-shot command-line client
- **Non-blocking networking** with `poll()`, pipelining, backpressure and half-close handling
- **Structured logging** (spdlog) with per-module levels; values are never logged
- **Tested** with GoogleTest, AddressSanitizer + UBSan, and `-Werror` CI on Linux (GCC) and
  macOS (Clang)

## Quick start

Requirements: CMake ≥ 3.25, Ninja, a C++20 compiler.

```sh
brew install cmake ninja      # macOS
cmake --preset debug
cmake --build --preset debug
./build/debug/apps/pumpkin-server          # listens on 127.0.0.1:7379
```

In another terminal:

```sh
./build/debug/apps/pumpkin-cli
```

```
127.0.0.1:7379> SET name Joe
OK
127.0.0.1:7379> GET name
"Joe"
127.0.0.1:7379> DEL name
(integer) 1
127.0.0.1:7379> GET name
(nil)
```

Or run a single request: `./build/debug/apps/pumpkin-cli GET name`. The text protocol also works over plain `nc 127.0.0.1 7379`.

Stop the server with Ctrl+C. Both programs take `--port` (and `--help`) to use another port.

Data is only kept in memory by default. To save it, give the server an existing directory:

```sh
mkdir -p ~/pumpkin-data
./build/debug/apps/pumpkin-server --dir ~/pumpkin-data
```

`--fsync` sets how often changes are forced onto the disk: `always` (before every `OK`), `everysec` (the default; a power cut can lose about the last second) or `no` (left to the OS).

## Development

```sh
cmake --build --preset debug && ctest --preset debug                        # build and run all tests
cmake --preset asan && cmake --build --preset asan && ctest --preset asan   # with sanitizers
clang-format --dry-run --Werror $(git ls-files '*.cpp' '*.hpp')             # formatting check
scripts/smoke-test.sh && scripts/load-test.sh                               # against a running server
```

Branches: `feat/*`, `fix/*`, `refactor/*` and `chore/*` are branched from `dev` and merged back
through pull requests; `dev` → `stage` → `prod`.

## Project layout

```
apps/                       pumpkin-server, pumpkin-cli
src/common/                 bytes (byte order), log (logging), stat (status codes)
src/applications/           pump-app-eng (key-value store), pump-app-pdo (orchestration),
                            pump-app-api (client API)
src/middlewares/            pump-mid-pbwp (binary protocol framing),
                            pump-mid-wal (log record format)
src/services/               pump-srv-net (networking), pump-srv-pwp (wire protocol),
                            pump-srv-cde (request dispatch), pump-srv-cms (configuration),
                            pump-srv-dms (saving to disk)
docs/protocols/             protocol specifications
scripts/                    smoke and load tests against a running server
tests/                      unit and integration tests, mirroring src/
```

Layers depend only on the layers below them: common → applications → middlewares → services → apps.

## License

Licensed under the [Apache License, Version 2.0](LICENSE).

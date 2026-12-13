# SHA256 Microservice 1.0

## Analyse

### License Check

The `LICENSE` file is the MIT license. Copyright lines name Literatecode (2010, 2014) and Ilia Levin (2022). MIT allows use, modification, and distribution, including selling copies, if the copyright and permission notice stay with the software.

The comment banner in `sha256.c` and `sha256.h` is the ISC-style Literatecode notice: permission to use, copy, modify, and distribute for any purpose, with or without fee, provided the copyright and permission notice appear in all copies.

There is no copyleft and no field-of-use limit in either notice. There is no conflict with converting this library into a microservice or with distributing that microservice from the Microservice Store. Keep both notices with the sources.

### Compatibility

The implementation is one translation unit, `sha256.c`, plus `sha256.h`. It does not use threads, locks, allocation, or a Universal Resource. Do not define `SHA256_SELF_TEST__`.

### Required Resources

No Required Resource

### Analysis

- SHA-256 stays inside the microservice. The digest is 32 bytes. An input longer than 244 bytes is split across `us_sha256_add` calls.
- `sha256_context` is 368 bytes. The one-shot path keeps that context on the stack. The streaming path keeps it inside the microservice.
- Public operations: init, add, end.

### Design Decisions

Implemented from the analysis. Streaming SHA-256 only. One session at a time. No Universal Resource.

## Test Environment

- Simulator: `make CONFIG=sim simulator`. Pass is `usTest : SUCCESS`.
- Board results:

| Core | Result |
|------|--------|
| Cortex-M0+ | pass |
| Cortex-M4 | pass |
| Cortex-M33 | pass |
| ESP32-C6 | pass |

# SHA-256 Microservice — Design & Implementation Summary

## Overview

This document summarises the conversion of the open-source **SHA256** library
(by Ilya O. Levin, https://github.com/ilvn/SHA256, commit `bea8d7a`) into an
embedded Microservice.

The library provides a streaming SHA-256 API with three functions using a
context (`sha256_t`):

- `void sha256_init(sha256_t *ctx);`
- `void sha256_add(sha256_t *ctx, const uint8_t *data, size_t len);`
- `void sha256_end(sha256_t *ctx, uint8_t *hash);`

All three underlying functions return `void`, so no return-value-to-status
mapping was done for the library calls; status is derived from the Microservice
session logic and IPC result.

## Custom Prompt Handling (libPrompt.md)

| Prompt Requirement | Handling |
|---|---|
| KeyLen support (128/192/256) | Not applicable — SHA-256 is a fixed 256-bit hash, no key length concept. Documented. |
| Support all modes | Not applicable — SHA-256 has no modes; single streaming API supported. Documented. |
| One session at a time, owner-locked via senderID (init/deinit) | Applied — `us_sha256_init` acquires the session and stores `senderID`; `add`/`end` verify the same `senderID`; `end` releases the session. |
| Stub large ctx with `void* ctx` in public header | Applied — `us_sha256_t { void* ctx; }` is opaque; the real `sha256_t` context lives inside the Microservice. |
| Document enabled/disabled features | Applied — README "Enabled / Disabled Features" section. |

## Step Application Table

| Step | Description | Status |
|---|---|---|
| File 1 | Add library record to `Libs/libraries.txt` | Applied |
| STEP2.1 | Header file name `us-Sha256.h` with `us_` prefix | Applied |
| STEP2.1.1 | Header include guard | Applied |
| STEP2.1.2 | Include `uService.h` | Applied |
| STEP2.1.3 | Define `usStatus` enum | Applied |
| STEP2.1.4 | Required macros/types (`US_SHA256_SIZE_BYTES`, `US_SHA256_MAX_CHUNK_BYTES`, `us_sha256_t`) | Applied |
| STEP2.1.5 | `SysStatus us_Sha256_Initialise(void);` | Applied |
| STEP2.1.6 | Public API with `us_` prefix (`us_sha256_init/add/end`) | Applied |
| STEP2.1.7 | Public-facing comments only (limitations documented) | Applied |
| STEP3.1.1 | Include open-source public header (`SHA256/sha256.h`) | Applied |
| STEP3.1.2 | Operation IDs with `usOp_` prefix | Applied |
| STEP3.1.3 | Request input structs | Applied (`add` only; `init`/`end` have no input) |
| STEP3.1.3.1 | Buffers copied into payload | Applied (`add.data`) |
| STEP3.1.3.2 | Request package <= 252 bytes | Applied (max chunk 224 bytes) |
| STEP3.1.3.3 | Skip struct for input-less ops | Applied (init/end) |
| STEP3.1.4 | Response output structs | Applied (`end.digest`) |
| STEP3.1.4.1 | Output buffers in payload | Applied (`end.digest` 32 bytes) |
| STEP3.1.4.2 | Response package <= 252 bytes | Applied (32-byte digest) |
| STEP3.1.4.3 | Skip struct for output-less ops | Applied (init/add) |
| STEP4.1 | main.c macros | Applied (`US_INVALID_SENDER_ID`) |
| STEP4.2 | main.c type definitions | Applied (`usSessionState`) |
| STEP4.3 | main.c private variables | Applied (`session`) |
| STEP4.4 | Switch cases per operation | Applied (init/add/end) |
| STEP4.4.1 | Call library API with matching signatures | Applied (`sha256_init/add/end`, all void) |
| STEP4.4.1.1 | Error log + sendError + return | Applied |
| STEP4.4.1.2 | Set status Success | Applied |
| STEP4.4.1.3 | Send response via exact Sys_SendMessage line | Applied |
| STEP4.4.1.4 | Reuse existing identifiers | Applied |
| STEP5.3 | Implement wrapper functions via `uService_RequestBlocker` | Applied |
| STEP5.3.1 | Timeout defined (2000ms) | Applied |
| STEP5.3.2 | Declare retVal/response/request | Applied |
| STEP5.3.3 | Prepare request (operation ID + length) | Applied |
| STEP5.3.3.2 | Copy input buffers to payload | Applied (`add`) |
| STEP5.3.4 | Exact `uService_RequestBlocker` line | Applied |
| STEP5.3.5 | Check retVal + response.header.status | Applied |
| STEP6.1 | Test app with expected/actual | Applied (3 NIST KATs) |
| STEP6.1.1 | Set testPass false on failure | Applied |
| STEP7.x | README (overview/credit/build/impl/limits) | Applied |
| STEP8.1 | Library source files in config | Applied (`Libs/SHA256/sha256.c`) |
| STEP8.2 | Library include dirs in config | Applied (`-ILibs/`) |
| STEP8.3 | Library CFLAGS | Not needed — library has no compile-time feature flags |
| File 9 | Patch on open-source library | Not applied — no modifications required |

## Notes

- The transport limit (252 bytes total, 8-byte header) drives
  `US_SHA256_MAX_CHUNK_BYTES = 224`, documented in the public header.
- No patch was created because the library requires no configuration or source
  modification to build and function correctly.
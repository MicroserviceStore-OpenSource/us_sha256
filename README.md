# SHA-256 Microservice

An embedded Microservice that provides SHA-256 cryptographic hashing for
Microcontrollers (Arm Cortex-M, RISC-V) running under the embedded
Microservice Runtime (eMR).

## Overview

This Microservice wraps the lightweight, streaming SHA-256 implementation
authored by **Ilya O. Levin** and made available in the public domain.

> **Credit & Ownership**
> - **Library:** SHA256
> - **Author / Owner:** Ilya O. Levin ([www.literatecode.com](http://www.literatecode.com))
> - **Repository:** https://github.com/ilvn/SHA256 (pinned commit `bea8d7a`)
> - **License:** ISC-style permissive license (see the repository `LICENSE`).
>
> **All credit for the SHA-256 algorithm implementation belongs to the
> original author.** This project only adapts the library into an isolated,
> access-controlled embedded Microservice; it does not change the cryptographic
> core.

The Microservice exposes a streaming API:

1. `us_sha256_init()` — acquire the hashing session and initialise context.
2. `us_sha256_add()`  — feed message chunks.
3. `us_sha256_end()`  — finalise and retrieve the 32-byte digest, releasing the session.

## Build and Run
 - Clone the open-source library and initialise the repository using `make init_repo`
    - It will clone the open-source library (see the version in the `Libs/libraries.txt`).
 - Copy the required `CPU Core SDK` from Microservice Store's Developer Dashboards to `Environment/CPU/`.
 - Generate a config file under `Configurations\`
 - Create a Microservice Store Package using `make package CONFIG=<CONFIG_NAME>`

## Running Test Simulator
You dont need and embedded target to run the tests. There is a simulator config where you can run the Microservice and a Test Application in the development environment (Linux).

Then run the simulator
 > make simulator CONFIG=sim

You should see the test results

```
$ make simulator CONFIG=sim

Running simulator (timeout 1s)...

========================================

    0 > Sha256 Microservice. Version : 1.0
    1 > Container : Microservice Test User App
    1 > Test 1 (empty string) : PASS
    1 > Test 2 ("abc") : PASS
    1 > usTest : SUCCESS

========================================
Simulator run complete.

```

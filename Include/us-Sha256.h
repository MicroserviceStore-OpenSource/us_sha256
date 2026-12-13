#ifndef US_SHA256_H
#define US_SHA256_H

#include "uService.h"

/*
 * Default Status
 */
typedef enum
{
    usStatus_Success = 0,
    /* Operation not defined or the access not granted */
    usStatus_InvalidOperation,
    /* Timeout occurred during the opereration */
    usStatus_Timeout,
    /* Microservice does not have any available session */
    usStatus_NoSessionSlotAvailable,
    /* Request to an invalid session */
    usStatus_InvalidSession,
    /* Invalid Parameter - Insufficient Input or Output Size  */
    usStatus_InvalidParam_UnsufficientSize,
    /* Invalid Parameter - Input or Output exceeds the allowed capacity  */
    usStatus_InvalidParam_SizeExceedAllowed,
    /* The developer can defines custom statuses */
    usStatus_CustomStart = 32
} usStatus;

/*
 * The size of a SHA-256 digest in bytes.
 */
#define US_SHA256_SIZE_BYTES        (32u)

/*
 * Maximum number of message bytes that can be submitted in a single
 * us_sha256_add() call.
 *
 * The underlying request package (including its 8-byte header, a 4-byte
 * length field and the streaming context handle) must not exceed 252 bytes.
 * Therefore the maximum data chunk per call is limited to 224 bytes.
 *
 * To hash messages larger than this limit, split the message into chunks of
 * at most US_SHA256_MAX_CHUNK_BYTES bytes and call us_sha256_add() repeatedly.
 */
#define US_SHA256_MAX_CHUNK_BYTES   (224u)

/*
 * Opaque streaming context handle.
 *
 * The actual SHA-256 context is held internally by the Microservice.
 * The caller only keeps this handle to reference an active hashing session.
 *
 * Usage:
 *   - Only ONE hashing session can be active at a time.
 *   - Call us_sha256_init() to acquire the session.
 *   - Feed data with one or more us_sha256_add() calls.
 *   - Call us_sha256_end() to obtain the digest and release the session.
 */
typedef struct
{
    void* ctx;
} us_sha256_t;

/*
 * Initialise the Microservice user library.
 */
SysStatus us_Sha256_Initialise(void);

/*
 * Begin a SHA-256 hashing session.
 *
 * Acquires the single hashing session and initialises the streaming context.
 * Returns usStatus_Success on success. If a session is already in use by
 * another caller, usStatus_NoSessionSlotAvailable is returned.
 */
usStatus us_sha256_init(us_sha256_t* p);

/*
 * Feed message data into the active hashing session.
 *
 * 'data' points to 'len' bytes to be hashed. 'len' must not exceed
 * US_SHA256_MAX_CHUNK_BYTES. Call multiple times to hash larger messages.
 */
usStatus us_sha256_add(us_sha256_t* p, const void* data, size_t len);

/*
 * Finalise the hashing session and produce the digest.
 *
 * Writes US_SHA256_SIZE_BYTES bytes of the resulting digest to 'digest'
 * and releases the hashing session.
 */
usStatus us_sha256_end(us_sha256_t* p, void* digest);

#endif /* US_SHA256_H */
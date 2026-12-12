#ifndef __US_INTERNAL_H
#define __US_INTERNAL_H

#include "uService.h"

#include "us-Sha256.h"

#include "SHA256/sha256.h"

/*
 * Operations supported by this Microservice.
 */
typedef enum
{
    usOp_init = 0,
    usOp_add,
    usOp_end
} usOperations;

/*
 * Request Package
 */
typedef struct
{
    uServicePackageHeader header;

    union
    {
        /* us_sha256_init : no additional input */

        struct
        {
            uint32_t len;
            uint8_t  data[US_SHA256_MAX_CHUNK_BYTES];
        } add;

        /* us_sha256_end : no additional input */
    } payload;
} usRequestPackage;

/*
 * Response Package
 */
typedef struct
{
    uServicePackageHeader header;

    union
    {
        /* us_sha256_init : no additional output */

        /* us_sha256_add : no additional output */

        struct
        {
            uint8_t digest[US_SHA256_SIZE_BYTES];
        } end;
    } payload;
} usResponsePackage;

#endif /* __US_INTERNAL_H */
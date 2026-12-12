/*
 * @file
 *
 * @brief Microservice API static library source file. This source file/library
 *        runs in the caller execution.
 *
 ******************************************************************************/

/********************************* INCLUDES ***********************************/

#include "us-Sha256.h"

#include "us_Internal.h"

#include "uService.h"

/***************************** MACRO DEFINITIONS ******************************/

/***************************** TYPE DEFINITIONS *******************************/
typedef struct
{
    struct
    {
        uint32_t initialised        : 1;
    } flags;

    /*
    * The "Execution Index" is a system wide enumaration by the Microservice Runtime
    * to interact with the Microservice.
    */
    uint32_t execIndex;
} uS_UserLibSettings;

/**************************** FUNCTION PROTOTYPES *****************************/

/******************************** VARIABLES ***********************************/
PRIVATE uS_UserLibSettings userLibSettings;

PRIVATE const char usUID[SYS_EXEC_NAME_MAX_LENGTH] = "SHA256";

/***************************** PRIVATE FUNCTIONS *******************************/

PRIVATE void* us_memcpy(void* destination, const void* source, size_t length)
{
    uint8_t* dst8 = (uint8_t*)destination;
    const uint8_t* src8 = (const uint8_t*)source;
    uint32_t* dst32;
    const uint32_t* src32;

    while (length >= sizeof(uint32_t) && ((((uintptr_t)dst8 | (uintptr_t)src8) & (sizeof(uint32_t) - 1u)) == 0u))
    {
        dst32 = (uint32_t*)dst8;
        src32 = (const uint32_t*)src8;
        *dst32 = *src32;
        dst8 += sizeof(uint32_t);
        src8 += sizeof(uint32_t);
        length -= sizeof(uint32_t);
    }

    while (length != 0u)
    {
        *dst8++ = *src8++;
        length--;
    }

    return destination;
}

PRIVATE void* us_memset(void* destination, int value, size_t length)
{
    uint8_t* dst8 = (uint8_t*)destination;
    uint8_t fill = (uint8_t)value;
    uint32_t fill32 = ((uint32_t)fill << 24) | ((uint32_t)fill << 16) | ((uint32_t)fill << 8) | (uint32_t)fill;
    uint32_t* dst32;

    while (length >= sizeof(uint32_t) && (((uintptr_t)dst8 & (sizeof(uint32_t) - 1u)) == 0u))
    {
        dst32 = (uint32_t*)dst8;
        *dst32 = fill32;
        dst8 += sizeof(uint32_t);
        length -= sizeof(uint32_t);
    }

    while (length != 0u)
    {
        *dst8++ = fill;
        length--;
    }

    return destination;
}

/***************************** PUBLIC FUNCTIONS *******************************/
#define INITIALISE_FUNCTIONEXPAND(a, b, c) a##b##c
#define INITIALISE_FUNCTION(name) INITIALISE_FUNCTIONEXPAND(us_, name, _Initialise)
SysStatus INITIALISE_FUNCTION(USERVICE_NAME_NONSTR)(void)
{
    /* Get the Microservice Index to interact with the Microservice */
    return uService_Initialise(usUID, &userLibSettings.execIndex);
}

usStatus us_sha256_init(us_sha256_t* p)
{
    const uint32_t timeoutInMs = 2000;
    SysStatus retVal;
    usResponsePackage response;
    usRequestPackage request;

    if (p == NULL)
    {
        return usStatus_InvalidParam_UnsufficientSize;
    }

    {
        request.header.operation = usOp_init;       /* Operation ID */
        request.header.length = sizeof(usRequestPackage);
    };

    retVal = uService_RequestBlocker(userLibSettings.execIndex, (uServicePackage*)&request, (uServicePackage*)&response, timeoutInMs);

    if (retVal == SysStatus_Success && response.header.status == usStatus_Success)
    {
        p->ctx = (void*)0;
        return usStatus_Success;
    }

    return (usStatus)response.header.status;
}

usStatus us_sha256_add(us_sha256_t* p, const void* data, size_t len)
{
    const uint32_t timeoutInMs = 2000;
    SysStatus retVal;
    usResponsePackage response;
    usRequestPackage request;

    if (p == NULL || (data == NULL && len != 0))
    {
        return usStatus_InvalidParam_UnsufficientSize;
    }

    if (len > US_SHA256_MAX_CHUNK_BYTES)
    {
        return usStatus_InvalidParam_SizeExceedAllowed;
    }

    {
        request.header.operation = usOp_add;        /* Operation ID */
        request.header.length = sizeof(usRequestPackage);
        /* Set Input parameters */
        request.payload.add.len = (uint32_t)len;
        if (len != 0)
        {
            us_memcpy(request.payload.add.data, data, len);
        }
    };

    retVal = uService_RequestBlocker(userLibSettings.execIndex, (uServicePackage*)&request, (uServicePackage*)&response, timeoutInMs);

    if (retVal == SysStatus_Success && response.header.status == usStatus_Success)
    {
        return usStatus_Success;
    }

    return (usStatus)response.header.status;
}

usStatus us_sha256_end(us_sha256_t* p, void* digest)
{
    const uint32_t timeoutInMs = 2000;
    SysStatus retVal;
    usResponsePackage response;
    usRequestPackage request;

    if (p == NULL || digest == NULL)
    {
        return usStatus_InvalidParam_UnsufficientSize;
    }

    {
        request.header.operation = usOp_end;        /* Operation ID */
        request.header.length = sizeof(usRequestPackage);
    };

    retVal = uService_RequestBlocker(userLibSettings.execIndex, (uServicePackage*)&request, (uServicePackage*)&response, timeoutInMs);

    if (retVal == SysStatus_Success && response.header.status == usStatus_Success)
    {
        /* Copy back the digest from the response package */
        us_memcpy(digest, response.payload.end.digest, US_SHA256_SIZE_BYTES);
        return usStatus_Success;
    }

    return (usStatus)response.header.status;
}
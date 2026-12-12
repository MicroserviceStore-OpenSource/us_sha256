/*******************************************************************************
 *
 * @file SysCall_UniversalResources.h
 *
 * @brief Universal Resources for System Call APIs
 *
 * ******************************************************************************
 *
 * Copyright (c) 2024-2025 ZAYA Tech Ltd - All rights reserved.
 *
 * Unauthorised copying of this file, via any medium is strictly prohibited.
 *
 ******************************************************************************/

#include <stdint.h>

#ifndef __SYSCALL_UNIVERSAL_RES_H
#define __SYSCALL_UNIVERSAL_RES_H

/* Universal Resource Versioning for Backward Compatibility Checks */
#define SYSCALL_UNIVERSAL_RESOURCES_VER_MAJOR       0
#define SYSCALL_UNIVERSAL_RESOURCES_VER_MINOR       9
#define SYSCALL_UNIVERSAL_RESOURCES_VER_MICRO       0

/********************************* INCLUDES ***********************************/

/************************ BUILT-IN UNIVERSAL RESOURCES ************************/

/* Universal Resource Flag (Bit 31) */
#define SYSCALL_UNIVERSAL_RESOURCE_MASK            (0x80000000UL)
/* Custom Universal Resource Flag (Bit 31 + 30) */
#define SYSCALL_UNIVERSAL_CUSTOM_RESOURCE_MASK     (0xC0000000UL)

/* Macro to check whether resource is a built-int universal resource */
#define SYSCALL_IS_UNIVERSAL_RESOURCE(__res)        \
            (((__res) & SYSCALL_UNIVERSAL_CUSTOM_RESOURCE_MASK) == SYSCALL_UNIVERSAL_RESOURCE_MASK)

/* Macro to check whether resource is a custom universal resource */
#define SYSCALL_IS_UNIVERSAL_CUSTOM_RESOURCE(__res) \
            (((__res) & SYSCALL_UNIVERSAL_CUSTOM_RESOURCE_MASK) == SYSCALL_UNIVERSAL_CUSTOM_RESOURCE_MASK)

/************************ BUILT-IN UNIVERSAL RESOURCES ************************/
#define SysResource_Uni_Test                        (SYSCALL_UNIVERSAL_RESOURCE_MASK)

/* Internet Connectivity */
#define SysResource_Uni_Internet                    (SYSCALL_UNIVERSAL_RESOURCE_MASK | 0x100)
#define SysResource_Uni_Internet_TLS                (SYSCALL_UNIVERSAL_RESOURCE_MASK | 0x140)

/* Security&Crypto */
#define SysResource_Uni_Crypto                      (SYSCALL_UNIVERSAL_RESOURCE_MASK | 0x200)
#define SysResource_Uni_Crypto_RNG                  (SYSCALL_UNIVERSAL_RESOURCE_MASK | 0x201)
#define SysResource_Uni_Crypto_PSA                  (SYSCALL_UNIVERSAL_RESOURCE_MASK | 0x202)

/* Storage */
#define SysResource_Uni_Storage                     (SYSCALL_UNIVERSAL_RESOURCE_MASK | 0x300)
#define SysResource_Uni_FileSystem                  (SYSCALL_UNIVERSAL_RESOURCE_MASK | 0x301)

/***************************** MACRO DEFINITIONS ******************************/
#define SYS_UNIVERSAL_RES_TLS_INVALID_SOCKET        ((int32_t)-1)

/***************************** TYPE DEFINITIONS *******************************/

/*
 * Data Structure to share/pass credentials to a Universal Resource API
 */
typedef struct
{
    struct
    {
        #define SYS_UNIVERSAL_RES_CREDENTIAL_TYPE_NONE              0
        /*
         * Credential without content but with a handle, such as Key Secure Storage Handle.
         * Please use SYS_UNIVERSAL_RES_CREDENTIAL_TYPE_REFERENCE instead of HANDLE for
         * authentication
         */
        #define SYS_UNIVERSAL_RES_CREDENTIAL_TYPE_HANDLE            1
        /*
         * Credential in RAW/Plain Format. Not Secure. 
         * Please use SYS_UNIVERSAL_RES_CREDENTIAL_TYPE_REFERENCE
         */
        #define SYS_UNIVERSAL_RES_CREDENTIAL_TYPE_RAW               2
        /*
         * Credential as a reference. Includes the key handle with a
         * authentication token.
         */
        #define SYS_UNIVERSAL_RES_CREDENTIAL_TYPE_REFERENCE         3
        /*
         * Credential from Delegated RootParams. The root param shall be
         * assigned to the delegated Execution.
         */
        #define SYS_UNIVERSAL_RES_CREDENTIAL_TYPE_ROOTPARAM         4

        /* Credential Type, see  SYS_UNIVERSAL_RES_CREDENTIAL_TYPE_<> above */
        uint32_t type                   : 4;
    } flags;
    
    /* Credential context depending the flags.type */
    union
    {
        uint32_t handle;
        struct
        {
            /* RAW Key content */
            const uint8_t* key;
            uint32_t keyLen;
        } raw;
        struct
        {
            /* Authenticate token length : SHA-256 */
            #define SYS_UNI_RES_AUTH_TOKEN_LEN          32
            const uint8_t* authToken;
            uint32_t authTokenLength;
            /* Reference key handle  */
            uint32_t handle;
        } reference;
        struct
        {
            uint32_t tag;
        } rootParam;
    } context;
} SysUniversalResourceCredentials;

/*************************** FUNCTION DEFINITIONS *****************************/

SysStatus Sys_Test_Get(uint32_t* testValue);

/******************************************************************************
 * RNG AS RESOURCE API
 ******************************************************************************/

/**
 * Get random values.
 *
 *  Random value may come from the custom target if it supports RNG/TRNG (HW/SW),
 *  and if there is a random genration requirement.
 *
 * @param len Length of the random value to generate
 * @param[out] buffer Buffer to store the random value
 *
 * @retval SysStatus_Success Success
 * @retval SysStatus_InvalidAccess The execution does not have the RNG resource assigned
 *
 * The buffer (len bytes) must be in the execution RAM range, otherwise the
 * execution is terminated.
 */
SysStatus Sys_GetRandom(uint32_t len, uint8_t* buffer);

/******************************************************************************
 * TLS AS RESOURCE API
 ******************************************************************************/


/*
 * Return a TLS Socket handle to be used for TLS connection.
 *
 * @param[out] socket Socket Handle
 * @param[out] status Status of the operation
 * 
 * @retval SysStatus
 */
SysStatus Sys_TLSGetSocket(int32_t* socket, int32_t* status);

/*
 * Establish a TLS connection using the provided socket and credentials.
 *
 * @param socket Socket Handle
 * @param rootCert Root Certificate Credentials
 * @param deviceCert Device Certificate Credentials
 * @param privateKey Private Key Credentials
 * @param url URL of the target server
 * @param urlLen Length of the URL
 * @param port Port number of the target server
 * @param timeout Timeout for the connection attempt
 * @param status Status of the operation
 *
 * @retval SysStatus
 */
SysStatus Sys_TLSConnect(int32_t socket,
                         SysUniversalResourceCredentials* rootCert,
                         SysUniversalResourceCredentials* deviceCert,
                         SysUniversalResourceCredentials* privateKey,
                         const char* url, uint16_t urlLen, uint16_t port, uint32_t timeout,
                         int32_t* status);

/*
 * Close the TLS connection associated with the provided socket.
 *
 * @param socket Socket Handle
 * @param status Status of the operation
 *
 * @retval SysStatus
 */
SysStatus Sys_TLSClose(int32_t socket, int32_t* status);

/*
 * Write data to the TLS connection associated with the provided socket.
 *
 * @param socket Socket Handle
 * @param buffer Buffer containing the data to write
 * @param len Length of the data to write
 * @param writtenLen Number of bytes written
 * @param status Status of the operation
 *
 * @retval SysStatus
 */
SysStatus Sys_TLSWrite(int32_t socket, const uint8_t* buffer, uint32_t len, uint32_t* writtenLen, int32_t* status);

/*
 * Read data from the TLS connection associated with the provided socket.
 *
 * @param socket Socket Handle
 * @param buffer Buffer to store the read data
 * @param len Length of the buffer
 * @param readLen Number of bytes read
 * @param status Status of the operation
 *
 * @retval SysStatus
 */
SysStatus Sys_TLSRead(int32_t socket, uint8_t* buffer, uint32_t len, uint32_t* readLen, int32_t* status);

/*
 * Perform periodic tasks for the TLS connection.
 *
 * @retval SysStatus
 */
SysStatus Sys_TLSPeriodic(void);

/******************************************************************************
 * STORAGE AS RESOURCE API
 ******************************************************************************/

/**
 * Returns the Microcontainer/Microservice NV Storage Size
 *
 * @param[out] storageSize Storage Size
 *
 * @retval SysStatus_Success Success.
 *
 */
SysStatus Sys_NVStorageGetSize(uint32_t* storageSize);

/**
 * Read data from the Microcontainer/Microservice NV Storage
 *
 * @param offset Storage Offset to read
 * @param length to be read length
 * @param[out] buffer Buffer to read into
 *
 * @retval SysStatus_Success Success.
 * @retval SysStatus_InvalidParameter Invalid Parameter (out of range)
 *
 */
SysStatus Sys_NVStorageRead(uint32_t offset, uint32_t length, uint8_t* buffer);

/**
 * Write data to the Microcontainer/Microservice NV Storage
 *
 * @param offset Storage Offset to write
 * @param length to be written length
 * @param buffer Buffer to write
 *
 * @retval SysStatus_Success Success.
 * @retval SysStatus_InvalidParameter Invalid Parameter (out of range)
 *
 */
SysStatus Sys_NVStorageWrite(uint32_t offset, uint32_t length, uint8_t* buffer);

/**
 * Perform a partial erasure of the Microcontainer/Microservice NV Storage.
 *
 * @param offset Storage Offset to write
 * @param length to be written length
 *
 * @retval SysStatus_Success Success.
 * @retval SysStatus_InvalidParameter Invalid Parameter (out of range)
 *
 */
SysStatus Sys_NVStorageErase(uint32_t offset, uint32_t length);

/**
 * Clears/Erases the whole Microcontainer/Microservice NV Storage
 *
 * @retval SysStatus_Success Success.
 *
 */
SysStatus Sys_NVStorageClear(void);

/*************************** SIMPLIFIED API DEFINITIONS *****************************/
/* Simplified API is an agnostic version of the Syscall API */

/* Resource Credentials Type, see SysUniversalResourceCredentials for details */
#define resource_credentials_t      SysUniversalResourceCredentials

/* Get Random Values, see Sys_GetRandom for details */
#define rng_get                     Sys_GetRandom

/* Get TLS Socket, see Sys_TLSGetSocket for details */
#define tls_getsocket               Sys_TLSGetSocket
/* Connect to TLS Server, see Sys_TLSConnect for details */
#define tls_connect                 Sys_TLSConnect
/* Close TLS Connection, see Sys_TLSClose for details */
#define tls_close                   Sys_TLSClose
/* Write to TLS Connection, see Sys_TLSWrite for details */
#define tls_write                   Sys_TLSWrite
/* Read from TLS Connection, see Sys_TLSRead for details */
#define tls_read                    Sys_TLSRead
/* Perform Periodic Tasks for TLS Connection, see Sys_TLSPeriodic for details */
#define tls_periodic                Sys_TLSPeriodic

/* Gets the NV Storage Size, see Sys_NVStorageGetSize for details */
#define nvmem_getsize               Sys_NVStorageGetSize
/* Reads from NV Storage, see Sys_NVStorageRead for details */
#define nvmem_read                  Sys_NVStorageRead
/* Writes to NV Storage, see Sys_NVStorageWrite for details */
#define nvmem_write                 Sys_NVStorageWrite
/* Erases a portion of NV Storage, see Sys_NVStorageErase for details */
#define nvmem_erase                 Sys_NVStorageErase
/* Clears the entire NV Storage, see Sys_NVStorageClear for details */
#define nvmem_clear                 Sys_NVStorageClear

#endif    /* __SYSCALL_UNIVERSAL_RES_H */

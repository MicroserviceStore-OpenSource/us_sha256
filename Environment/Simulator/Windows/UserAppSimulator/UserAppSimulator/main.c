/* Enable all the log levels */
#define LOG_INFO_ENABLED        1
#define LOG_WARNING_ENABLED     1
#define LOG_ERROR_ENABLED       1
#include "SysCall.h"

#include "us-Sha256.h"

int main(void)
{
    SysStatus retVal;
    bool testPass = true;

    LOG_PRINTF(" > Container : Microservice Test User App");

    SYS_INITIALISE_IPC_MESSAGEBOX(retVal, 4);

    retVal = us_Sha256_Initialise();
    if (retVal != SysStatus_Success)
    {
        if (retVal == SysStatus_NotFound)
        {
            LOG_PRINTF(" > us_Sha256 does not exists.");
        }
        else
        {
            LOG_PRINTF(" > us_Sha256_Initialise failed with error %d. Exiting the User Application...", retVal);
        }
        Sys_Exit();
    }

    /* Test Cases */
    {
        /* NIST FIPS 180-4 known-answer tests for SHA-256 */

        /* Test 1: "abba" (empty message) */
        {
            /* SHA-256("") =
               e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855 */
            const uint8_t expected[US_SHA256_SIZE_BYTES] =
            {
                0xe3, 0xb0, 0xc4, 0x42, 0x98, 0xfc, 0x1c, 0x14,
                0x9a, 0xfb, 0xf4, 0xc8, 0x99, 0x6f, 0xb9, 0x24,
                0x27, 0xae, 0x41, 0xe4, 0x64, 0x9b, 0x93, 0x4c,
                0xa4, 0x95, 0x99, 0x1b, 0x78, 0x52, 0xb8, 0x55
            };
            uint8_t actual[US_SHA256_SIZE_BYTES] = { 0 };
            us_sha256_t handle;
            bool match = true;
            usStatus st;

            st = us_sha256_init(&handle);
            if (st != usStatus_Success) { testPass = false; match = false; }

            st = us_sha256_end(&handle, actual);
            if (st != usStatus_Success) { testPass = false; match = false; }

            for (uint32_t i = 0; i < US_SHA256_SIZE_BYTES; i++)
            {
                if (actual[i] != expected[i]) { match = false; break; }
            }
            if (!match) { testPass = false; }
            LOG_PRINTF(" > Test 1 (empty string) : %s", match ? "PASS" : "FAIL");
        }

        /* Test 2: "abc" */
        {
            /* SHA-256("abc") =
               ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad */
            const char msg[] = "abc";
            const uint8_t expected[US_SHA256_SIZE_BYTES] =
            {
                0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
                0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
                0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
                0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad
            };
            uint8_t actual[US_SHA256_SIZE_BYTES] = { 0 };
            us_sha256_t handle;
            bool match = true;
            usStatus st;

            st = us_sha256_init(&handle);
            if (st != usStatus_Success) { testPass = false; match = false; }

            st = us_sha256_add(&handle, msg, 3);
            if (st != usStatus_Success) { testPass = false; match = false; }

            st = us_sha256_end(&handle, actual);
            if (st != usStatus_Success) { testPass = false; match = false; }

            for (uint32_t i = 0; i < US_SHA256_SIZE_BYTES; i++)
            {
                if (actual[i] != expected[i]) { match = false; break; }
            }
            if (!match) { testPass = false; }
            LOG_PRINTF(" > Test 2 (\"abc\") : %s", match ? "PASS" : "FAIL");
        }

        #if 0
        /* Test 3: Multi-chunk streaming
           "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq" (56 bytes)
           split into two us_sha256_add() calls */
        {
            /* SHA-256 =
               248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1 */
            const char* part1 = "abcdbcdecdefdefgefghfghi";       /* 24 bytes */
            const char* part2 = "jhijkijkljklmklmnlmnomnopnopq";   /* 29 bytes */
            const uint8_t expected[US_SHA256_SIZE_BYTES] =
            {
                0x24, 0x8d, 0x6a, 0x61, 0xd2, 0x06, 0x38, 0xb8,
                0xe5, 0xc0, 0x26, 0x93, 0x0c, 0x3e, 0x60, 0x39,
                0xa3, 0x3c, 0xe4, 0x59, 0x64, 0xff, 0x21, 0x67,
                0xf6, 0xec, 0xed, 0xd4, 0x19, 0xdb, 0x06, 0xc1
            };
            uint8_t actual[US_SHA256_SIZE_BYTES] = { 0 };
            us_sha256_t handle;
            bool match = true;
            usStatus st;

            st = us_sha256_init(&handle);
            if (st != usStatus_Success) { testPass = false; match = false; }

            st = us_sha256_add(&handle, part1, 24);
            if (st != usStatus_Success) { testPass = false; match = false; }

            st = us_sha256_add(&handle, part2, 29);
            if (st != usStatus_Success) { testPass = false; match = false; }

            st = us_sha256_end(&handle, actual);
            if (st != usStatus_Success) { testPass = false; match = false; }

            for (uint32_t i = 0; i < US_SHA256_SIZE_BYTES; i++)
            {
                if (actual[i] != expected[i]) { match = false; break; }
            }
            if (!match) { testPass = false; }
            LOG_PRINTF(" > Test 3 (multi-chunk) : %s", match ? "PASS" : "FAIL");
        }
        #endif
    }

    LOG_PRINTF(" > usTest : %s", testPass ? "SUCCESS" : "FAIL");
    /* Exit the Container */
    Sys_Exit();

    return 0;
}
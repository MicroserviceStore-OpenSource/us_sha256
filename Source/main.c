#define LOG_ERROR_ENABLED   1
#define LOG_WARNING_ENABLED 1
#define LOG_INFO_ENABLED    1
#include "uService.h"

#include "us-Sha256.h"

#include "us_Internal.h"

#ifndef CFG_US_MAX_NUM_OF_SESSION
#define CFG_US_MAX_NUM_OF_SESSION   1       /* Let us allow one session at a time */
#endif

#define US_INVALID_SENDER_ID    (0xFFu)

typedef struct
{
    struct
    {
        uint32_t sessionActive  : 1;
    } flags;

    uint8_t ownerID;
    sha256_context ctx;
} usSessionState;

PRIVATE void startService(void);
PRIVATE void processRequest(uint8_t senderID, usRequestPackage* request);
PRIVATE void sendError(uint8_t receiverID, uint16_t operation, uint8_t status);

PRIVATE usSessionState session;

int main()
{
    SysStatus retVal;

    uService_PrintIntro();

    SYS_INITIALISE_IPC_MESSAGEBOX(retVal, CFG_US_MAX_NUM_OF_SESSION);
    if (retVal != SysStatus_Success)
    {
        LOG_ERROR("Failed to initialise MessageBox. Error : %d", retVal);
    }
    else
    {
        startService();
    }

    LOG_ERROR("Exiting the Microservice...");
    Sys_Exit();
}

PRIVATE void startService(void)
{
    usRequestPackage request;

    uint32_t sequenceNo; (void)sequenceNo;
    usStatus responseStatus;
    uint8_t senderID = 0xFF;

    while (true)
    {
        bool dataReceived = false;
        uint32_t receivedLen = 0;
        responseStatus = usStatus_Success;

        (void)Sys_IsMessageReceived(&dataReceived, &receivedLen, &sequenceNo);
        if (!dataReceived || receivedLen == 0)
        {
            /* Sleep until receive an IPC message */
            Sys_WaitForEvent(SysEvent_IPCMessage, 0);

            continue;
        }

        if (receivedLen <= USERVICE_PACKAGE_HEADER_SIZE)
        {
            responseStatus = usStatus_InvalidParam_UnsufficientSize;
            LOG_PRINTF(" > Unsufficint Mandatory Received Length (%d)/(%d)",
                receivedLen, USERVICE_PACKAGE_HEADER_SIZE);
        }

        /* Get the message */
        (void)Sys_ReceiveMessage(&senderID, (uint8_t*)&request, receivedLen, &sequenceNo);

        /* Do not process the message if there was an error */
        if (responseStatus != usStatus_Success)
        {
            sendError(senderID, request.header.operation, responseStatus);
            continue;
        }

        /* Process the request */
        processRequest(senderID, &request);
    }
}

PRIVATE void processRequest(uint8_t senderID, usRequestPackage* request)
{
    SysStatus retVal = SysStatus_Success;
    /*
     * Zero-copy IPC stores a pointer to this buffer until the peer
     * ReceiveMessage; it must outlive processRequest (and any WaitForEvent
     * on this thread). Same rule on every PIE architecture.
     */
    static usResponsePackage response;
    uint32_t sequenceNo;
    (void)retVal;

    response.header = request->header;

    switch (request->header.operation)
    {
        case usOp_init:
        {
            /* Only one session at a time; acquire it for this sender */
            if (session.flags.sessionActive)
            {
                LOG_ERROR("Session already in use by sender %d", session.ownerID);
                sendError(senderID, request->header.operation, usStatus_NoSessionSlotAvailable);
                return;
            }

            sha256_init(&session.ctx);
            session.flags.sessionActive = 1;
            session.ownerID = senderID;

            response.header.status = usStatus_Success;
            response.header.length = sizeof(usResponsePackage);
            (void)Sys_SendMessage(senderID, (uint8_t*)&response, sizeof(usResponsePackage), &sequenceNo);
            break;
        }

        case usOp_add:
        {
            if (!session.flags.sessionActive || session.ownerID != senderID)
            {
                LOG_ERROR("No active session for sender %d", senderID);
                sendError(senderID, request->header.operation, usStatus_InvalidSession);
                return;
            }

            if (request->payload.add.len > US_SHA256_MAX_CHUNK_BYTES)
            {
                LOG_ERROR("Add length %d exceeds allowed %d",
                    request->payload.add.len, US_SHA256_MAX_CHUNK_BYTES);
                sendError(senderID, request->header.operation, usStatus_InvalidParam_SizeExceedAllowed);
                return;
            }

            sha256_hash(&session.ctx, request->payload.add.data, (size_t)request->payload.add.len);

            response.header.status = usStatus_Success;
            response.header.length = sizeof(usResponsePackage);
            (void)Sys_SendMessage(senderID, (uint8_t*)&response, sizeof(usResponsePackage), &sequenceNo);
            break;
        }

        case usOp_end:
        {
            if (!session.flags.sessionActive || session.ownerID != senderID)
            {
                LOG_ERROR("No active session for sender %d", senderID);
                sendError(senderID, request->header.operation, usStatus_InvalidSession);
                return;
            }

            sha256_done(&session.ctx, response.payload.end.digest);

            /* Release the session */
            session.flags.sessionActive = 0;
            session.ownerID = US_INVALID_SENDER_ID;

            response.header.status = usStatus_Success;
            response.header.length = sizeof(usResponsePackage);
            (void)Sys_SendMessage(senderID, (uint8_t*)&response, sizeof(usResponsePackage), &sequenceNo);
            break;
        }

        /* Unrecognised operation */
        default:
            sendError(senderID, response.header.operation, usStatus_InvalidOperation);
            break;
    }
}

PRIVATE void sendError(uint8_t receiverID, uint16_t operation, uint8_t status)
{
    uint32_t sequenceNo;
    static usResponsePackage response;
    (void)sequenceNo;

    response.header.operation = operation;
    response.header.status = status;
    response.header.length = 0;

    (void)Sys_SendMessage(receiverID, (uint8_t*)&response, sizeof(response), &sequenceNo);
}
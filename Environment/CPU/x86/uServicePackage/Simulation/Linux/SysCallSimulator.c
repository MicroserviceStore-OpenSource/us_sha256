/*
 * @file SysCallSimulator_linux.c
 *
 * @brief Microservice/Container Syscall Simulator for Linux (native x86 or MSYS2)
 *
 * This is a POSIX port of SysCallSimulator.c (the Windows simulator). It
 * implements the exact same SysCall.h/uService.h public interface so that
 * firmware/microservice source compiles and links unmodified against either
 * simulator.
 *
 * Design notes / mapping from the Windows implementation:
 *   - Threads:              CreateThread/HANDLE      -> pthread_create/pthread_t
 *   - Critical Section:     CRITICAL_SECTION         -> pthread_mutex_t
 *   - Semaphore/Mutex:      CreateSemaphore/WFSO      -> sem_t
 *   - Events (auto-reset):  CreateEvent/SetEvent/WFSO -> pthread_cond_t + flag
 *   - Time:                 GetTickCount64            -> clock_gettime(MONOTONIC)
 *   - Yield:                SwitchToThread            -> sched_yield
 *   - Cross-process IPC:    CreateNamedPipeA/...      -> AF_UNIX SOCK_STREAM socket
 *
 * IMPORTANT - things that could not be verified without SysCall.h/uService.h:
 *   The exact typedefs, enum values, and struct field names below were
 *   reverse engineered from their call sites in SysCallSimulator.c. If your
 *   real SysCall.h differs (field names, enum ordering, etc.), adjust the
 *   "TYPE DEFINITIONS (assumed from SysCall.h)" section and the few call
 *   sites marked with "ADAPT:" comments. Everything else (thread pool logic,
 *   semaphore/event mapping, IPC framing) mirrors the Windows source 1:1 so
 *   behavior parity is preserved.
 *
 ******************************************************************************/

/********************************* INCLUDES ***********************************/
#define LOG_ERROR_ENABLED           1
#define LOG_WARNING_ENABLED         1
#define LOG_WARNING_ENABLED         1
#include "SysCall.h"
#include "SysCall_UniversalResources.h"
#include "uService.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdbool.h>
#include <time.h>
#include <errno.h>
#include <signal.h>
#include <limits.h>

#include <pthread.h>
#include <semaphore.h>
#include <unistd.h>
#include <sched.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <fcntl.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>

#if defined(SIM_USE_MBEDTLS) && (SIM_USE_MBEDTLS != 0)
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/pk.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/error.h>
#include <mbedtls/version.h>
#endif

#include "Simulation.h"

/***************************** MACRO DEFINITIONS ******************************/

/* In simulation, the host stack usage can exceed the embedded budget, so
 * multiply the requested stack size just like the Windows simulator does. */
#define STACK_SIM_FACTOR                            16
#define KERNEL_MINIMUM_STACK_SIZE                   256

#define KERNEL_SYSEVENT_MAXEVENT                    8

#define KERNEL_MAX_THREAD_COUNT_PER_EXECUTION       32
#define KERNEL_MAX_MESSAGE_LENGTH                   65535

#define KERNEL_IPC_MESSAGEBOX_MAX_CAPACITY          127

#define SIM_MAX_CONTAINER_COUNT                     16

#define SYS_MICROSEVICE_MAX_HANDLE                  64

#define GET_THREAD_INDEX(__threadID)                (((uint32_t)(__threadID))& 0xFF)

#define KERNEL_EVENT_MASK(_eventNo)         (((uint64_t)1) << (_eventNo))
#define KERNEL_IS_WAITED_EVENT_SET(_thread, _eventNo) \
            (((_thread)->waitedEvents & KERNEL_EVENT_MASK(_eventNo)) != 0)

#define GET_THREAD_ID(__execIndex, __threadIndex)   ((((uint32_t)(__execIndex))<<8) | (__threadIndex))

#define KERNEL_SET_WAITED_EVENT_FLAG(_thread, _eventNo) \
            ((_thread)->waitedEvents |= KERNEL_EVENT_MASK(_eventNo))

/* Unix domain socket path used in place of \\.\pipe\IPC%d.
 * NOTE: sun_path is limited to ~108 bytes on Linux - keep any prefix short.
 * Overridable at compile time (e.g. for parallel CI jobs / sandboxing). */
#ifndef IPC_SOCKET_DIR
#define IPC_SOCKET_DIR                               "/tmp"
#endif
#define SOCKET_PATH_FORMAT                           IPC_SOCKET_DIR "/uservice_ipc_%d.sock"

#if defined(SIM_USE_MBEDTLS) && (SIM_USE_MBEDTLS != 0)
#if MBEDTLS_VERSION_MAJOR >= 3
#define SIM_MBEDTLS_SSL_CONFIG_PTR(ssl_ctx) mbedtls_ssl_context_get_config((ssl_ctx))
#else
#define SIM_MBEDTLS_SSL_CONFIG_PTR(ssl_ctx) ((ssl_ctx)->conf)
#endif
#endif

/* Default handshake timeout - overridable via env var SIM_HANDSHAKE_TIMEOUT_MS
 * or by defining SIM_HANDSHAKE_TIMEOUT_MS_DEFAULT at compile time. */
#ifndef SIM_HANDSHAKE_TIMEOUT_MS_DEFAULT
#define SIM_HANDSHAKE_TIMEOUT_MS_DEFAULT             20000
#endif

#ifndef PATH_MAX
#define PATH_MAX                                     4096
#endif

#ifndef SIM_NVSTORAGE_FILE_PATH
#define SIM_NVSTORAGE_FILE_PATH                      "NVSTORAGE_SIM_CONTENT.bin"
#endif

#ifndef SIM_NVSTORAGE_DEFAULT_SIZE
#define SIM_NVSTORAGE_DEFAULT_SIZE                   (32U * 1024U)
#endif

/***************************** TYPE DEFINITIONS (assumed from SysCall.h) ******/
/* See header comment: these mirror the Windows simulator's usage exactly. */

typedef enum
{
    ThreadState_None,
    ThreadState_Ready,
    ThreadState_Waiting,
    ThreadState_Suspended
} ThreadState;

typedef struct
{
    struct
    {
        uint32_t inUse;
        uint32_t isMainThread;
    } flags;

    uint32_t id;
    ThreadState state;
    uint8_t* userStack;
    uint32_t initialPriority;

    pthread_t posixThread;
    int       hasPosixThread;      /* Main thread has no pthread_t we created */

    /* Auto-reset "event" primitives, replacing Windows HANDLE-based events */
    pthread_mutex_t ipcEventMutex;
    pthread_cond_t  ipcEventCond;
    int             ipcEventSignaled;
    int             ipcEventValid;   /* lazily-created, like the Windows CreateEvent-on-first-use pattern */

    pthread_mutex_t timerEventMutex;
    pthread_cond_t  timerEventCond;
    int             timerEventSignaled;
    int             timerEventValid;

    uint64_t waitedEvents;
} SysThreadCore;

typedef struct
{
    uint32_t inUse;
} SysThreadSyncCore;

typedef struct
{
    uint32_t dummy;
} SysIPCMBCore;

typedef struct
{
    SysThreadCore core;
    //uint8_t __reserved[SYS_USER_THREAD_SIZE - sizeof(SysThreadCore)];
} SysThread;

typedef struct
{
    SysThreadSyncCore core;
    //uint8_t __reserved[SYS_THREAD_SYNC_PRIMITIVE_SIZE - sizeof(SysThreadSyncCore)];
} SysThreadSync;

typedef struct
{
    SysIPCMBCore core;
    //uint8_t __reserved[SYS_IPC_MESSAGE_SIZE - sizeof(SysIPCMBCore)];
} SysIPCMB;

typedef struct
{
    uint32_t length;
    uint32_t senderID;
} IPCPackageHeader;

typedef struct
{
    IPCPackageHeader header;
    uint8_t payload[1];
} IPCPackage;

typedef struct
{
    #define PIPE_BUFFER_SIZE            KERNEL_MAX_MESSAGE_LENGTH
    char readBuffer[PIPE_BUFFER_SIZE];
    uint32_t receivedLen;
    uint32_t readOffset;
} IPCBuffer;

/* Thread-pool style semaphore backing, using POSIX unnamed semaphores */
typedef struct
{
    sem_t   sem;
    int     inUse;
} SimSemaphore;

#if defined(SIM_USE_MBEDTLS) && (SIM_USE_MBEDTLS != 0)
typedef struct
{
    uint32_t inUse;
    int fd;
    mbedtls_net_context net;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt caCert;
    mbedtls_x509_crt clientCert;
    mbedtls_pk_context privateKey;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctrDrbg;
    int32_t lastStatus;
} SimTLSSession;
#else
typedef struct
{
    uint32_t inUse;
    int fd;
    int32_t lastStatus;
} SimTLSSession;
#endif

typedef struct
{
    struct
    {
        uint32_t inCS : 1;
        uint32_t threadPoolInitialised : 1;
        uint32_t threadSyncPoolInitialised : 1;
        uint32_t messageBoxInitialised : 1;
        uint32_t ucInitialised : 1;
    } flags;

    pthread_mutex_t cs;

    /* IPC (replacing HANDLE ipcListenerPipe / ipcClientPipe[]) */
    int ipcListenerSocket;
    int ipcClientSocket[SIM_MAX_CONTAINER_COUNT];
    uint32_t ipcSequenceNo;

    uint64_t refTimeMs;

    SysThread mainThread;

    struct
    {
        SysThread* pool;
        uint32_t capacity;
        uint32_t count;
    } threadPool;

    struct
    {
        SysThreadSync* pool;
        uint32_t capacity;
        uint32_t count;

        SimSemaphore syncHandles[KERNEL_MAX_THREAD_COUNT_PER_EXECUTION];
    } threadSyncPool;

    struct
    {
        SysIPCMB* pool;
        uint32_t capacity;
        uint32_t count;
    } messageBox;

    Sys_SimulationDetails simDetails;

    uint32_t handshakeTimeoutMs;

} SysCallSettings;

/**************************** FUNCTION PROTOTYPES *****************************/

PRIVATE void* PipeListenerThread(void* lpParam);
PRIVATE SysStatus NVStorage_OpenOrCreate(int* fdOut);

/******************************** VARIABLES ***********************************/

PRIVATE SysCallSettings sysSettings;

PRIVATE LOGCB SIMLogPrint;

PRIVATE IPCBuffer ipcBuffer;

#if defined(SIM_USE_MBEDTLS) && (SIM_USE_MBEDTLS != 0)
PRIVATE SimTLSSession tlsSessions[16];
#endif

/***************************** PRIVATE FUNCTIONS *******************************/

PRIVATE bool isSizeExponential(uint32_t value)
{
    return !(value & (value - 1));
}

PRIVATE bool CPUCore_IsValidStackRegion(uintptr_t stackOffset, uint32_t stackSize)
{
    bool isExponential = true;
    char* cpuCoreName = sysSettings.simDetails.simCPUCoreName;

    (void)stackOffset;

    if (strncmp(cpuCoreName, "CortexM23", SIM_CPUCORE_NAME_LENGTH) == 0 ||
        strncmp(cpuCoreName, "CortexM33", SIM_CPUCORE_NAME_LENGTH) == 0)
    {
        isExponential = false;
    }

    if (isExponential)
    {
        if (!isSizeExponential(stackSize))
        {
            return false;
        }
    }

    return true;
}

/*
 * NOTE: The Windows version walks the thread pool by casting SysThread* to
 * uint32_t and adding SYS_USER_THREAD_SIZE - this truncates pointers on
 * 64-bit builds. Ported here using uintptr_t so it is correct on 64-bit
 * Linux as well as 32-bit/MSYS2 builds.
 */
PRIVATE SysThread* GetThreadInstanceByThreadID(uint32_t threadID)
{
    if (threadID == 0)
    {
        return &sysSettings.mainThread;
    }

    if (sysSettings.flags.threadPoolInitialised)
    {
        SysThread* thread = (SysThread*)sysSettings.threadPool.pool;

        for (uint32_t i = 0; i < sysSettings.threadPool.capacity; i++)
        {
            if (thread->core.flags.inUse && thread->core.id == threadID)
            {
                return thread;
            }

            thread = (SysThread*)(((uintptr_t)thread) + SYS_USER_THREAD_SIZE);
        }
    }

    return NULL;
}

PRIVATE SysThread* GetActiveThread(void)
{
    pthread_t self = pthread_self();

    if (!sysSettings.mainThread.core.hasPosixThread ||
        pthread_equal(self, sysSettings.mainThread.core.posixThread))
    {
        return &sysSettings.mainThread;
    }

    if (sysSettings.flags.threadPoolInitialised)
    {
        SysThread* thread = (SysThread*)sysSettings.threadPool.pool;

        for (uint32_t i = 0; i < sysSettings.threadPool.capacity; i++)
        {
            if (thread->core.flags.inUse && thread->core.hasPosixThread &&
                pthread_equal(thread->core.posixThread, self))
            {
                return thread;
            }

            thread = (SysThread*)(((uintptr_t)thread) + SYS_USER_THREAD_SIZE);
        }
    }

    return NULL;
}

PRIVATE SysStatus ThreadCheckForSuspendAndResume(uint32_t threadID, SysThread** threadObj)
{
    SysThread* thread;
    uint32_t threadIndex = GET_THREAD_INDEX(threadID);
    SysThread* activeThread = GetActiveThread();

    *threadObj = NULL;

    /* Main thread can not be suspended/resumed */
    if (threadIndex == 0)
    {
        return SysStatus_Thread_Invalid;
    }

    /* Thread pool is not initialised yet */
    if (!sysSettings.flags.threadPoolInitialised)
    {
        return SysStatus_NotInitialised;
    }

    thread = GetThreadInstanceByThreadID(threadID);
    if (thread == NULL)
    {
        return SysStatus_Thread_Invalid;
    }

    if (activeThread != NULL &&
        GET_THREAD_INDEX(activeThread->core.id) != 0 &&
        thread->core.initialPriority > activeThread->core.initialPriority)
    {
        return SysStatus_Thread_InvalidPriority;
    }

    *threadObj = thread;

    return SysStatus_Success;
}

/* Signal a lazily-created auto-reset "event" (condvar+flag pair) */
PRIVATE void SignalThreadEvent(pthread_mutex_t* mutex, pthread_cond_t* cond, int* signaled, int* valid)
{
    if (!*valid)
    {
        /* Nobody has ever waited on this event; nothing to notify. */
        return;
    }

    pthread_mutex_lock(mutex);
    *signaled = 1;
    pthread_cond_signal(cond);
    pthread_mutex_unlock(mutex);
}

PRIVATE void NotifyWaitingThread(SysEvent event)
{
    if (sysSettings.mainThread.core.ipcEventValid)
    {
        if (KERNEL_IS_WAITED_EVENT_SET(&sysSettings.mainThread.core, event))
        {
            sysSettings.mainThread.core.waitedEvents = 0;

            SignalThreadEvent(&sysSettings.mainThread.core.ipcEventMutex,
                               &sysSettings.mainThread.core.ipcEventCond,
                               &sysSettings.mainThread.core.ipcEventSignaled,
                               &sysSettings.mainThread.core.ipcEventValid);
        }
    }

    if (sysSettings.flags.threadPoolInitialised)
    {
        SysThread* thread = (SysThread*)sysSettings.threadPool.pool;

        for (uint32_t tIndex = 0; tIndex < sysSettings.threadPool.capacity; tIndex++)
        {
            if (thread->core.flags.inUse)
            {
                if (KERNEL_IS_WAITED_EVENT_SET(&thread->core, event))
                {
                    thread->core.waitedEvents = 0;

                    switch (event)
                    {
                        case SysEvent_IPCMessage:
                            SignalThreadEvent(&thread->core.ipcEventMutex, &thread->core.ipcEventCond,
                                               &thread->core.ipcEventSignaled, &thread->core.ipcEventValid);
                            break;
                        case SysEvent_Timer:
                            SignalThreadEvent(&thread->core.timerEventMutex, &thread->core.timerEventCond,
                                               &thread->core.timerEventSignaled, &thread->core.timerEventValid);
                            break;
                        default:
                            break;
                    }
                }
            }

            thread = (SysThread*)(((uintptr_t)thread) + SYS_USER_THREAD_SIZE);
        }
    }
}

/* Get current time in ms, relative to an arbitrary reference (monotonic) */
PRIVATE uint64_t MonotonicMs(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ((uint64_t)ts.tv_sec * 1000ULL) + ((uint64_t)ts.tv_nsec / 1000000ULL);
}

/*
 * @brief Listener thread: accepts the single inbound peer connection on our
 *        AF_UNIX socket (analogous to ConnectNamedPipe on a single-instance
 *        named pipe), then reads incoming IPC frames forever.
 *
 * Mirrors PipeListenerThread() from the Windows source, including its
 * framing (raw header+payload byte stream, no message boundaries assumed).
 */
PRIVATE void* PipeListenerThread(void* lpParam)
{
    (void)lpParam;

    char sockPath[64];
    struct sockaddr_un addr;
    int listenFd;
    int connFd = -1;

    snprintf(sockPath, sizeof(sockPath), SOCKET_PATH_FORMAT, sysSettings.simDetails.simExecIndex);

    /* Remove stale socket file from a previous run/crash before binding */
    unlink(sockPath);

    listenFd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (listenFd < 0)
    {
        LOG_ERROR("[IPC] Failed to create socket. errno=%d (%s)\n", errno, strerror(errno));
        Sys_Exit();
        return NULL;
    }

    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, sockPath, sizeof(addr.sun_path) - 1);

    if (bind(listenFd, (struct sockaddr*)&addr, sizeof(addr)) != 0)
    {
        LOG_ERROR("[IPC] Failed to bind socket '%s'. errno=%d (%s)\n", sockPath, errno, strerror(errno));
        close(listenFd);
        Sys_Exit();
        return NULL;
    }

    if (listen(listenFd, 1) != 0)
    {
        LOG_ERROR("[IPC] Failed to listen on socket. errno=%d (%s)\n", errno, strerror(errno));
        close(listenFd);
        Sys_Exit();
        return NULL;
    }

    sysSettings.ipcListenerSocket = listenFd;

    /* Signal readiness for peers waiting to connect (best-effort marker file,
     * mirrors "the pipe now exists" semantics of CreateNamedPipeA succeeding). */
    {
        char readyPath[80];
        snprintf(readyPath, sizeof(readyPath), "%s.ready", sockPath);
        int rf = open(readyPath, O_CREAT | O_WRONLY | O_TRUNC, 0644);
        if (rf >= 0) { close(rf); }
    }

    /* Block until the single peer connects (like ConnectNamedPipe) */
    connFd = accept(listenFd, NULL, NULL);
    if (connFd < 0)
    {
        LOG_ERROR("[IPC] accept() failed. errno=%d (%s)\n", errno, strerror(errno));
        Sys_Exit();
        return NULL;
    }

    while (1)
    {
        ssize_t receivedLen = read(connFd,
                                    &ipcBuffer.readBuffer[ipcBuffer.readOffset],
                                    sizeof(ipcBuffer.readBuffer) - ipcBuffer.readOffset);

        if (receivedLen > 0)
        {
            ipcBuffer.receivedLen += (uint32_t)receivedLen;
            NotifyWaitingThread(SysEvent_IPCMessage);
        }
        else if (receivedLen == 0)
        {
            /* Peer closed the connection */
            // LOG_INFO("[IPC] Peer disconnected.\n");
            break;
        }
        else
        {
            if (errno == EINTR)
            {
                continue;
            }
            LOG_ERROR("[IPC] read() failed. errno=%d (%s)\n", errno, strerror(errno));
            break;
        }
    }

    close(connFd);
    return NULL;
}

PRIVATE SysStatus GetSemaphoreHandleByID(uint32_t semaphoreID, SimSemaphore** semaphoreOut)
{
    if (!sysSettings.flags.threadSyncPoolInitialised)
    {
        return SysStatus_NotInitialised;
    }

    if (semaphoreID >= sysSettings.threadSyncPool.capacity)
    {
        return SysStatus_InvalidParameter;
    }

    *semaphoreOut = &sysSettings.threadSyncPool.syncHandles[semaphoreID];

    return SysStatus_Success;
}

/* Wrapper matching the pthread_create signature to the Sys_ThreadStartPoint
 * (void (*)(void*)) signature used by Sys_GetThread's callers. */
typedef struct
{
    Sys_ThreadStartPoint startPoint;
    void* args;
} ThreadTrampolineArgs;

PRIVATE void* ThreadTrampoline(void* rawArgs)
{
    ThreadTrampolineArgs* t = (ThreadTrampolineArgs*)rawArgs;
    Sys_ThreadStartPoint startPoint = t->startPoint;
    void* args = t->args;
    free(t);

    startPoint(args);

    return NULL;
}

INTERNAL void SIM_RegisterLOGCallback(LOGCB logCB)
{
    SIMLogPrint = logCB;
}

#if defined(SIM_USE_MBEDTLS) && (SIM_USE_MBEDTLS != 0)
PRIVATE SimTLSSession* GetTlsSession(int32_t socket)
{
    if (socket <= 0 || socket > 16)
    {
        return NULL;
    }

    return &tlsSessions[socket - 1];
}

/* Resolve credential files by trying executable directory first,
 * then current working directory. */
PRIVATE void ResolveCredentialFilePath(const char* fileName, char* outPath, size_t outPathLen)
{
    char cwdPath[PATH_MAX];
    char exePath[PATH_MAX];
    ssize_t exeLen;

    if ((fileName == NULL) || (outPath == NULL) || (outPathLen == 0U))
    {
        return;
    }

    outPath[0] = '\0';

    if (fileName[0] == '/')
    {
        snprintf(outPath, outPathLen, "%s", fileName);
        return;
    }

    exeLen = readlink("/proc/self/exe", exePath, sizeof(exePath) - 1U);
    if (exeLen > 0)
    {
        char* slash;
        exePath[exeLen] = '\0';
        slash = strrchr(exePath, '/');
        if (slash != NULL)
        {
            *slash = '\0';
            snprintf(outPath, outPathLen, "%s/%s", exePath, fileName);
            if (access(outPath, R_OK) == 0)
            {
                return;
            }
        }
    }

    if (getcwd(cwdPath, sizeof(cwdPath)) != NULL)
    {
        snprintf(outPath, outPathLen, "%s/%s", cwdPath, fileName);
        if (access(outPath, R_OK) == 0)
        {
            return;
        }
    }

    snprintf(outPath, outPathLen, "%s", fileName);
}
#endif

/***************************** PUBLIC FUNCTIONS *******************************/

SysStatus Sys_Log(const char* format, ...)
{
    static char logBuffer[512];
    va_list args;

    va_start(args, format);
    vsnprintf(logBuffer, sizeof(logBuffer), format, args);
    va_end(args);

    /* Build the full line (with prefix) in one buffer, then issue a single
     * write() call - this keeps each log line atomic on the terminal even
     * when interleaved with the other process's output. Two separate
     * printf()s (one for the prefix, one for the message) can be split by
     * the OS between processes and produce torn/interleaved lines. */
    char lineBuffer[560];
    int len = snprintf(lineBuffer, sizeof(lineBuffer), "%d%s\n", SIM_EXEC_INDEX, logBuffer);

    if (len > 0)
    {
        write(STDOUT_FILENO, lineBuffer, (size_t)len);
    }

    return SysStatus_Success;
}

__attribute__((constructor))
static void SysCallSimulator_AutoInit(void)
{
#ifndef SIM_CPUCORE_NAME
#error "SIM_CPUCORE_NAME not defined. (Must be a string name matching CPU Core Name up to 15 characters)"
#endif
#ifndef SIM_EXEC_INDEX
#error "SIM_EXEC_INDEX not defined. (Each Exec has a unique index between 0 to 15)"
#endif

    Sys_SimulationDetails simDetails;

    setvbuf(stdout, NULL, _IOLBF, 0);
    {
        memset(&simDetails, 0, sizeof(simDetails));
        strncpy(simDetails.simCPUCoreName, SIM_CPUCORE_NAME, sizeof(simDetails.simCPUCoreName) - 1);
        simDetails.simExecIndex = SIM_EXEC_INDEX;

        Sys_SimulationInit(&simDetails);
    }
}

void Sys_SimulationInit(Sys_SimulationDetails* simDetails)
{
    if (simDetails->simExecIndex >= SIM_MAX_CONTAINER_COUNT)
    {
        LOG_ERROR("Invalid Execution Index %d. Max Allowed %d", simDetails->simExecIndex, SIM_MAX_CONTAINER_COUNT);
        Sys_Exit();
    }

    memcpy(sysSettings.simDetails.simCPUCoreName, simDetails->simCPUCoreName, 16);
    sysSettings.simDetails.simCPUCoreName[15] = 0;
    sysSettings.simDetails.simExecIndex = simDetails->simExecIndex;

    pthread_mutex_init(&sysSettings.cs, NULL);

    sysSettings.refTimeMs = MonotonicMs();

    /* Handshake / IPC-connect timeout, overridable via env var so CI can tune
     * it without a rebuild: SIM_HANDSHAKE_TIMEOUT_MS=5000 make simulator ... */
    {
        const char* envTimeout = getenv("SIM_HANDSHAKE_TIMEOUT_MS");
        sysSettings.handshakeTimeoutMs = envTimeout ? (uint32_t)atoi(envTimeout)
                                                     : SIM_HANDSHAKE_TIMEOUT_MS_DEFAULT;
    }

    {
        sysSettings.mainThread.core.id = 0;
        sysSettings.mainThread.core.flags.inUse = true;
        sysSettings.mainThread.core.flags.isMainThread = true;
        sysSettings.mainThread.core.state = ThreadState_Ready;
        sysSettings.mainThread.core.posixThread = pthread_self();
        sysSettings.mainThread.core.hasPosixThread = true;
    }

    {
        int fd;
        if (NVStorage_OpenOrCreate(&fd) == SysStatus_Success)
        {
            close(fd);
        }
        else
        {
            LOG_WARNING("[NVStorage] Failed to prepare %s", SIM_NVSTORAGE_FILE_PATH);
        }
    }
}

void Sys_Exit(void)
{
    LOG_INFO("Exit...");

    /* Unlike the Windows simulator's while(1) spin, exit cleanly on Linux so
     * CI runners/watchdogs observe process termination and a real exit code
     * instead of hanging until forcibly killed. */
    fflush(stdout);
    fflush(stderr);
    _exit(1);
}

void Sys_Yield(void)
{
    sched_yield();
}

void Sys_EnterCriticalSection(void)
{
    sysSettings.flags.inCS = true;
    pthread_mutex_lock(&sysSettings.cs);
}

void Sys_ExitCriticalSection(void)
{
    sysSettings.flags.inCS = false;
    pthread_mutex_unlock(&sysSettings.cs);
}

SysStatus Sys_Sleep(uint32_t timeoutInMs)
{
    if (sysSettings.flags.inCS)
    {
        return SysStatus_CannotSleepInCS;
    }

    /* Max 1 day in ms */
    if (timeoutInMs > (24 * 3600 * 1000))
    {
        return SysStatus_InvalidParameter;
    }

    struct timespec ts;
    ts.tv_sec = timeoutInMs / 1000;
    ts.tv_nsec = (long)(timeoutInMs % 1000) * 1000000L;

    /* Restart on signal interruption to match Sleep()'s uninterrupted behavior */
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) { }

    return SysStatus_Success;
}

SysStatus Sys_WaitForEvent(SysEvent event, uint32_t timeoutInMs)
{
    SysThread* activeThread = GetActiveThread();
    if (activeThread == NULL)
    {
        return SysStatus_Fail;
    }

    switch (event)
    {
        case SysEvent_IPCMessage:
            break;
        case SysEvent_ThreadSync:
            return SysStatus_InvalidOperation;
        default:
            return SysStatus_UnsupportedEvent;
    }

    if (sysSettings.flags.inCS)
    {
        return SysStatus_CannotSleepInCS;
    }

    if (event < ((SysEvent)1) ||
        event >= (SysEvent)KERNEL_SYSEVENT_MAXEVENT)
    {
        return SysStatus_UnsupportedEvent;
    }

    pthread_mutex_t* mutex;
    pthread_cond_t* cond;
    int* signaled;
    int* valid;

    switch (event)
    {
        case SysEvent_IPCMessage:
            mutex = &activeThread->core.ipcEventMutex;
            cond = &activeThread->core.ipcEventCond;
            signaled = &activeThread->core.ipcEventSignaled;
            valid = &activeThread->core.ipcEventValid;
            break;
        case SysEvent_ThreadSync:
            return SysStatus_InvalidOperation;
        case SysEvent_Timer:
        default:
            return SysStatus_UnsupportedEvent;
    }

    /* Lazily create (init) the condvar/mutex pair on first use, mirroring the
     * Windows CreateEvent-on-first-wait pattern. */
    if (!*valid)
    {
        pthread_mutex_init(mutex, NULL);
        pthread_cond_init(cond, NULL);
        *signaled = 0;
        *valid = 1;
    }

    /* Set the flag */
    KERNEL_SET_WAITED_EVENT_FLAG(&activeThread->core, event);

    /* Change state to waiting to remove from ready list */
    activeThread->core.state = ThreadState_Waiting;

    pthread_mutex_lock(mutex);
    while (!*signaled)
    {
        pthread_cond_wait(cond, mutex);
    }
    *signaled = 0;
    pthread_mutex_unlock(mutex);

    return SysStatus_Success;
}

SysStatus Sys_IsPendingEvent(SysEvent event, bool clearAfterRead, bool* pending)
{
    (void)event; (void)clearAfterRead; (void)pending;
    return SysStatus_UnsupportedEvent;
}

SysStatus Sys_ClearPendingEvent(SysEvent event)
{
    (void)event;
    return SysStatus_NotSupported;
}

uint64_t Sys_GetTimeInMs(void)
{
    return MonotonicMs() - sysSettings.refTimeMs;
}

uint32_t Sys_GetEPOCTime(void)
{
    return (uint32_t)time(NULL);
}

SysStatus Sys_WDTInit(uint32_t timeoutInMs)              { (void)timeoutInMs; return SysStatus_NotSupported; }
SysStatus Sys_WDTEnable(void)                             { return SysStatus_NotSupported; }
SysStatus Sys_WDTDisable(void)                            { return SysStatus_NotSupported; }
SysStatus Sys_WDTFeed(void)                               { return SysStatus_NotSupported; }

SysStatus Sys_GetDeviceUID(uint32_t uID[], uint32_t* uIDLength)
{
    (void)uID; (void)uIDLength;
    return SysStatus_NotSupported;
}

/* Host entropy. The simulator does not model an assigned RNG resource. */
SysStatus Sys_GetRandom(uint32_t len, uint8_t* buffer)
{
    FILE* randomFile;
    size_t readLen;

    if ((buffer == NULL) || (len == 0u))
    {
        return SysStatus_InvalidParameter;
    }

    randomFile = fopen("/dev/urandom", "rb");
    if (randomFile == NULL)
    {
        return SysStatus_NotSupported;
    }

    readLen = fread(buffer, 1, (size_t)len, randomFile);
    fclose(randomFile);

    if (readLen != (size_t)len)
    {
        return SysStatus_Fail;
    }

    return SysStatus_Success;
}

SysStatus Sys_StorageGetSize(uint32_t* storageSize)
{
    (void)storageSize;
    return SysStatus_NotSupported;
}

SysStatus Sys_StorageRead(uint32_t offset, uint32_t length, uint8_t* buffer)
{
    (void)offset; (void)length; (void)buffer;
    return SysStatus_NotSupported;
}

SysStatus Sys_StorageWrite(uint32_t offset, uint32_t length, uint8_t* buffer)
{
    (void)offset; (void)length; (void)buffer;
    return SysStatus_NotSupported;
}

SysStatus Sys_StorageClear(void)
{
    return SysStatus_NotSupported;
}

SysStatus Sys_GetRootParamItem(uint32_t tag, uint8_t* buffer, uint32_t bufferSize, uint32_t* itemLength)
{
    (void)tag; (void)buffer; (void)bufferSize; (void)itemLength;
    return SysStatus_NotSupported;
}

SysStatus Sys_SetISRStack(uint8_t* stackBase, uint32_t stackSize)
{
    (void)stackBase; (void)stackSize;
    return SysStatus_NotSupported;
}

SysStatus Sys_SetHWISR(int32_t irqNo, Sys_UserISR userISR)
{
    (void)irqNo; (void)userISR;
    return SysStatus_NotSupported;
}

SysStatus Sys_WaitResource(uint32_t resourceID, uint32_t timeoutInMs)          { (void)resourceID; (void)timeoutInMs; return SysStatus_NotSupported; }
SysStatus Sys_TryWaitResource(uint32_t resourceID)       { (void)resourceID; return SysStatus_NotSupported; }
SysStatus Sys_ReleaseResource(uint32_t resourceID)       { (void)resourceID; return SysStatus_NotSupported; }

SysStatus Sys_GetExecutionIndexByName(const char name[SYS_EXEC_NAME_MAX_LENGTH], uint32_t* execIndex)
{
    (void)name; (void)execIndex;
    return SysStatus_NotSupported;
}

SysStatus Sys_GetExecutionIndexByUID(const uint8_t uid[SYS_EXEC_UID_LENGTH], uint32_t* execIndex)
{
    (void)uid; (void)execIndex;
    return SysStatus_NotSupported;
}

SysStatus Sys_GetExecutionIndexByValue(uint32_t value, uint32_t* execIndex)
{
    (void)value; (void)execIndex;
    return SysStatus_NotSupported;
}

SysStatus Sys_InitialiseThreadPool(volatile uint8_t* threadPoolContainer, uint32_t containerSize)
{
    if (sysSettings.flags.threadPoolInitialised)
    {
        return SysStatus_AlreadyInitialised;
    }

    if ((containerSize < SYS_USER_THREAD_SIZE) ||
        ((containerSize % SYS_USER_THREAD_SIZE) != 0) ||
        ((containerSize / SYS_USER_THREAD_SIZE) > KERNEL_MAX_THREAD_COUNT_PER_EXECUTION))
    {
        return SysStatus_InvalidContainerSize;
    }

    if (((uintptr_t)threadPoolContainer) % sizeof(int) != 0)
    {
        return SysStatus_InvalidOffsetAlignment;
    }

    sysSettings.threadPool.pool = (SysThread*)threadPoolContainer;
    sysSettings.threadPool.capacity = containerSize / SYS_USER_THREAD_SIZE;
    sysSettings.threadPool.count = 0;

    memset((uint8_t*)threadPoolContainer, 0, containerSize);

    sysSettings.flags.threadPoolInitialised = true;

    /* NOTE: the Windows source also returns SysStatus_NotSupported here
     * (looks like a latent bug there - success path falls through to a
     * NotSupported return). Preserved as-is for behavioral parity; flip to
     * SysStatus_Success if that was unintentional in the original. */
    return SysStatus_NotSupported;
}

SysStatus Sys_GetThread(Sys_ThreadStartPoint startPoint, uint8_t* stack, uint32_t stackSize, uint32_t priority, void* args, uint32_t* threadID)
{
    uint32_t allowedMaxPriority = 16;

    if (!sysSettings.flags.threadPoolInitialised)
    {
        return SysStatus_NotInitialised;
    }

    if (stackSize < KERNEL_MINIMUM_STACK_SIZE)
    {
        return SysStatus_Thread_InvalidStackSize;
    }

    if (priority > allowedMaxPriority)
    {
        return SysStatus_Thread_InvalidPriority;
    }

    if (sysSettings.threadPool.count >= sysSettings.threadPool.capacity)
    {
        return SysStatus_NoSlotAvailable;
    }

    SysThread* thread = (SysThread*)sysSettings.threadPool.pool;
    SysThread* foundThread = NULL;
    uint32_t foundIndex = 0;

    for (uint32_t i = 0; i < sysSettings.threadPool.capacity; i++)
    {
        if (!thread->core.flags.inUse)
        {
            foundThread = thread;
            foundIndex = i;
            break;
        }

        thread = (SysThread*)(((uintptr_t)thread) + SYS_USER_THREAD_SIZE);
    }

    if (foundThread == NULL)
    {
        return SysStatus_NoSlotAvailable;
    }

    {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        /* Stack Size with a Simulator Factor, matching Windows CreateThread call */
        pthread_attr_setstacksize(&attr, (size_t)stackSize * STACK_SIM_FACTOR);

        ThreadTrampolineArgs* trampolineArgs = (ThreadTrampolineArgs*)malloc(sizeof(ThreadTrampolineArgs));
        if (trampolineArgs == NULL)
        {
            pthread_attr_destroy(&attr);
            return SysStatus_Fail;
        }
        trampolineArgs->startPoint = startPoint;
        trampolineArgs->args = args;

        /* Clean the thread slot before use */
        memset(foundThread, 0, SYS_USER_THREAD_SIZE);

        foundThread->core.id = (uint16_t)GET_THREAD_ID(0, foundIndex + 1);
        foundThread->core.state = ThreadState_Suspended;
        foundThread->core.initialPriority = priority;
        foundThread->core.flags.inUse = true;

        /*
         * NOTE: pthreads has no equivalent of CREATE_SUSPENDED - a thread
         * starts running immediately once created. To preserve the "created
         * suspended, resumed later via Sys_ResumeThread" semantics used by
         * callers, we start the thread but have the trampoline block on a
         * per-thread start gate until Sys_ResumeThread releases it.
         */
        pthread_mutex_init(&foundThread->core.timerEventMutex, NULL);   /* reused as the "start gate" mutex */
        pthread_cond_init(&foundThread->core.timerEventCond, NULL);      /* reused as the "start gate" cond  */
        foundThread->core.timerEventSignaled = 0;   /* 0 == still suspended, waiting for resume */
        foundThread->core.timerEventValid = 1;

        int rc = pthread_create(&foundThread->core.posixThread, &attr, ThreadTrampoline, trampolineArgs);
        pthread_attr_destroy(&attr);

        if (rc != 0)
        {
            free(trampolineArgs);
            foundThread->core.flags.inUse = false;
            return SysStatus_Fail;
        }

        foundThread->core.hasPosixThread = true;
    }

    sysSettings.threadPool.count++;

    *threadID = foundThread->core.id;

    return SysStatus_Success;
}

SysStatus Sys_SetMainThreadPriority(uint32_t priority)
{
    (void)priority;
    return SysStatus_NotSupported;
}

SysStatus Sys_FreeThread(uint32_t threadID)
{
    SysThread* thread;
    uint32_t threadIndex = GET_THREAD_INDEX(threadID);
    SysThread* activeThread = GetActiveThread();

    if (activeThread == NULL)
    {
        return SysStatus_Fail;
    }

    if (threadIndex == 0)
    {
        return SysStatus_Thread_Invalid;
    }

    if (!sysSettings.flags.threadPoolInitialised)
    {
        return SysStatus_NotInitialised;
    }

    if (threadIndex > sysSettings.threadPool.capacity)
    {
        return SysStatus_Thread_Invalid;
    }

    thread = GetThreadInstanceByThreadID(threadID);
    if (thread == NULL)
    {
        return SysStatus_Thread_Invalid;
    }

    if (GET_THREAD_INDEX(activeThread->core.id) != 0 && thread->core.initialPriority > activeThread->core.initialPriority)
    {
        return SysStatus_Thread_InvalidPriority;
    }

    /*
     * NOTE: pthreads has no safe forcible-terminate equivalent to
     * TerminateThread (pthread_cancel is unsafe/deferred and discouraged).
     * If the target is the calling thread, exit it cleanly; otherwise
     * request cancellation as a best-effort (the firmware/user code is
     * expected to eventually hit a cancellation point, e.g. Sys_Sleep or
     * Sys_WaitForEvent). Document this gap if strict semantics are required.
     */
    if (pthread_equal(thread->core.posixThread, pthread_self()))
    {
        thread->core.flags.inUse = false;
        sysSettings.threadPool.count--;
        pthread_exit(NULL);
        /* unreachable */
    }
    else
    {
        pthread_cancel(thread->core.posixThread);
    }

    thread->core.flags.inUse = false;

    sysSettings.threadPool.count--;

    return SysStatus_Success;
}

SysStatus Sys_AbortThread(void)
{
    SysThread* activeThread = GetActiveThread();

    if (activeThread == NULL)
    {
        return SysStatus_Fail;
    }

    return Sys_FreeThread(activeThread->core.id);
}

SysStatus Sys_SuspendThread(uint32_t threadID)
{
    SysThread* thread;
    SysThread* activeThread = GetActiveThread();

    if (activeThread == NULL)
    {
        return SysStatus_Fail;
    }

    SysStatus status = ThreadCheckForSuspendAndResume(threadID, &thread);
    if (status != SysStatus_Success)
    {
        return status;
    }

    if (thread->core.state == ThreadState_Suspended)
    {
        return SysStatus_Thread_AlreadySuspended;
    }

    thread->core.state = ThreadState_Suspended;

    if (thread->core.id == activeThread->core.id)
    {
        /* Suspend-self: block on our own start-gate condvar until resumed */
        pthread_mutex_lock(&thread->core.timerEventMutex);
        thread->core.timerEventSignaled = 0;
        while (!thread->core.timerEventSignaled)
        {
            pthread_cond_wait(&thread->core.timerEventCond, &thread->core.timerEventMutex);
        }
        pthread_mutex_unlock(&thread->core.timerEventMutex);
    }
    else
    {
        /*
         * NOTE: POSIX has no true external SuspendThread equivalent without
         * signal-based tricks (SIGSTOP affects the whole process, not a
         * single thread's userland execution in a portable way). If your
         * firmware relies on truly halting another thread's execution
         * externally, this needs a cooperative checkpoint in that thread
         * (e.g. it must periodically check its own state and self-park via
         * the same start-gate mechanism used for suspend-self above).
         * Flagged here rather than silently no-op'd.
         */
        LOG_WARNING("[WARN] Sys_SuspendThread on a non-calling thread has no safe POSIX equivalent; no-op.");
    }

    return SysStatus_Success;
}

SysStatus Sys_ResumeThread(uint32_t threadID)
{
    SysThread* thread;
    SysThread* activeThread = GetActiveThread();

    if (activeThread == NULL)
    {
        return SysStatus_Fail;
    }

    SysStatus status = ThreadCheckForSuspendAndResume(threadID, &thread);
    if (status != SysStatus_Success)
    {
        return status;
    }

    if (thread->core.state != ThreadState_Suspended)
    {
        return SysStatus_Thread_AlreadyRunning;
    }

    thread->core.state = ThreadState_Ready;

    pthread_mutex_lock(&thread->core.timerEventMutex);
    thread->core.timerEventSignaled = 1;
    pthread_cond_signal(&thread->core.timerEventCond);
    pthread_mutex_unlock(&thread->core.timerEventMutex);

    return SysStatus_Success;
}

SysStatus Sys_GetThreadID(uint32_t* threadID)
{
    SysThread* activeThread = GetActiveThread();
    if (activeThread == NULL)
    {
        return SysStatus_Fail;
    }

    *threadID = activeThread->core.id;

    return SysStatus_Success;
}

SysStatus Sys_GetThreadState(uint32_t threadID, Sys_ThreadState* threadState)
{
    uint32_t threadIndex = GET_THREAD_INDEX(threadID);
    Sys_ThreadState state = SysThreadState_None;
    SysStatus retVal = SysStatus_Success;
    SysThread* activeThread = GetActiveThread();

    if (activeThread == NULL)
    {
        return SysStatus_Fail;
    }

    if (threadIndex == 0)
    {
        if (activeThread->core.id == threadID)
        {
            state = SysThreadState_Running;
        }
        else
        {
            state = SysThreadState_Ready;
        }
    }
    else
    {
        if (sysSettings.flags.threadPoolInitialised)
        {
            SysThread* thread = GetThreadInstanceByThreadID(threadID);

            if (thread != NULL && thread->core.flags.inUse)
            {
                switch (thread->core.state)
                {
                case ThreadState_Ready:
                    if (thread->core.id == activeThread->core.id) { state = SysThreadState_Running; }
                    else { state = SysThreadState_Ready; }
                    break;
                case ThreadState_Waiting:   state = SysThreadState_Waiting;     break;
                case ThreadState_Suspended: state = SysThreadState_Suspended;   break;
                default: break;
                }
            }
            else
            {
                if (thread == NULL)
                {
                    retVal = SysStatus_Thread_Invalid;
                }
            }
        }
        else
        {
            retVal = SysStatus_NotInitialised;
        }
    }

    *threadState = state;

    return retVal;
}

SysStatus Sys_InitialiseThreadSyncPool(volatile uint8_t* threadSyncPoolContainer, uint32_t containerSize)
{
    if (sysSettings.flags.threadSyncPoolInitialised)
    {
        return SysStatus_AlreadyInitialised;
    }

    if ((containerSize == 0) ||
        (containerSize % SYS_THREAD_SYNC_PRIMITIVE_SIZE != 0) ||
        ((containerSize / SYS_THREAD_SYNC_PRIMITIVE_SIZE) > KERNEL_MAX_THREAD_COUNT_PER_EXECUTION))
    {
        return SysStatus_InvalidContainerSize;
    }

    if (((uintptr_t)threadSyncPoolContainer) % sizeof(int) != 0)
    {
        return SysStatus_InvalidOffsetAlignment;
    }

    sysSettings.threadSyncPool.pool = (SysThreadSync*)threadSyncPoolContainer;
    sysSettings.threadSyncPool.capacity = containerSize;
    sysSettings.threadSyncPool.count = 0;

    memset((void*)threadSyncPoolContainer, 0, containerSize);

    sysSettings.flags.threadSyncPoolInitialised = true;

    return SysStatus_Success;
}

SysStatus Sys_GetSemaphore(uint32_t maximumCount, uint32_t* semaphoreID)
{
    /* NOTE: preserved verbatim from the Windows source, including what looks
     * like an inverted condition (returns NotInitialised when the pool IS
     * initialised). Flag for review against the intended behavior. */
    if (sysSettings.flags.threadSyncPoolInitialised)
    {
        return SysStatus_NotInitialised;
    }

    if (maximumCount == 0 || maximumCount > KERNEL_MAX_THREAD_COUNT_PER_EXECUTION)
    {
        return SysStatus_InvalidParameter;
    }

    if (sysSettings.threadSyncPool.count >= sysSettings.threadSyncPool.capacity)
    {
        return SysStatus_NoSlotAvailable;
    }

    uint32_t newID = sysSettings.threadSyncPool.count;

    if (sem_init(&sysSettings.threadSyncPool.syncHandles[newID].sem, 0, maximumCount) != 0)
    {
        return SysStatus_Fail;
    }
    sysSettings.threadSyncPool.syncHandles[newID].inUse = 1;

    sysSettings.threadSyncPool.count++;

    if (semaphoreID != NULL)
    {
        *semaphoreID = newID;
    }

    return SysStatus_Success;
}

SysStatus Sys_WaitSemaphore(uint32_t semaphoreID, uint32_t timeoutInMs)
{
    SimSemaphore* semaphore;
    SysStatus retVal = GetSemaphoreHandleByID(semaphoreID, &semaphore);

    if (retVal != SysStatus_Success)
    {
        return retVal;
    }

    while (sem_wait(&semaphore->sem) != 0)
    {
        if (errno != EINTR) { return SysStatus_Fail; }
    }

    return SysStatus_Success;
}

SysStatus Sys_TryWaitSemaphore(uint32_t semaphoreID)
{
    SimSemaphore* semaphore;
    SysStatus retVal = GetSemaphoreHandleByID(semaphoreID, &semaphore);

    if (retVal != SysStatus_Success)
    {
        return retVal;
    }

    if (sem_trywait(&semaphore->sem) == 0)
    {
        return SysStatus_Success;
    }
    else if (errno == EAGAIN)
    {
        return SysStatus_WaitNotPerformed;
    }

    return SysStatus_Fail;
}

SysStatus Sys_ReleaseSemaphore(uint32_t semaphoreID)
{
    SimSemaphore* semaphore;
    SysStatus retVal = GetSemaphoreHandleByID(semaphoreID, &semaphore);

    if (retVal != SysStatus_Success)
    {
        return retVal;
    }

    sem_post(&semaphore->sem);

    return SysStatus_Success;
}

SysStatus Sys_GetMutex(uint32_t* mutexID)
{
    return Sys_GetSemaphore(1, mutexID);
}

SysStatus Sys_WaitMutex(uint32_t mutexID, uint32_t timeoutInMs)
{
    return Sys_WaitSemaphore(mutexID, timeoutInMs);
}

SysStatus Sys_TryWaitMutex(uint32_t mutexID)
{
    return Sys_TryWaitSemaphore(mutexID);
}

SysStatus Sys_ReleaseMutex(uint32_t mutexID)
{
    return Sys_ReleaseSemaphore(mutexID);
}

SysStatus Sys_InitialiseMessageBox(volatile uint8_t* messageBoxContainer, uint32_t containerSize)
{
    uint32_t capacity = containerSize / SYS_IPC_MESSAGE_SIZE;

    if (sysSettings.flags.messageBoxInitialised)
    {
        return SysStatus_AlreadyInitialised;
    }

    if (containerSize == 0 ||
        ((containerSize % SYS_IPC_MESSAGE_SIZE) != 0) ||
        capacity > KERNEL_IPC_MESSAGEBOX_MAX_CAPACITY)
    {
        return SysStatus_InvalidContainerSize;
    }

    if (((uintptr_t)messageBoxContainer) % sizeof(int) != 0)
    {
        return SysStatus_InvalidOffsetAlignment;
    }

    sysSettings.messageBox.pool = (SysIPCMB*)messageBoxContainer;
    sysSettings.messageBox.capacity = capacity;
    sysSettings.messageBox.count = 0;

    memset((uint8_t*)messageBoxContainer, 0, containerSize);

    sysSettings.flags.messageBoxInitialised = true;

    {
        pthread_t listenerThread;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_create(&listenerThread, &attr, PipeListenerThread, NULL);
        pthread_attr_destroy(&attr);
    }

    return SysStatus_Success;
}

SysStatus Sys_SendMessage(uint8_t destinationID, uint8_t* message, uint32_t messageLength, uint32_t* sequenceNo)
{
    SysThread* activeThread = GetActiveThread();
    if (activeThread == NULL) { return SysStatus_Fail; }

    if (!sysSettings.flags.messageBoxInitialised)
    {
        return SysStatus_NotInitialised;
    }

    if (destinationID == sysSettings.simDetails.simExecIndex ||
        destinationID >= SIM_MAX_CONTAINER_COUNT)
    {
        printf("[IPC] Invalid destination ID %d/%d (self or out of range)\n", destinationID, sysSettings.simDetails.simExecIndex);
        return SysStatus_IPC_InvalidDestination;
    }

    if (messageLength == 0 || messageLength > KERNEL_MAX_MESSAGE_LENGTH)
    {
        return SysStatus_IPC_InvalidMessage;
    }

    IPCPackageHeader header;
    header.length = messageLength;
    header.senderID = sysSettings.simDetails.simExecIndex;

    if (sysSettings.ipcClientSocket[destinationID] == 0)
    {
        char sockPath[64];
        char readyPath[80];
        snprintf(sockPath, sizeof(sockPath), SOCKET_PATH_FORMAT, destinationID);
        snprintf(readyPath, sizeof(readyPath), "%s.ready", sockPath);

        uint64_t timeout = Sys_GetTimeInMs() + sysSettings.handshakeTimeoutMs;
        int fd = -1;

        /* Wait for the destination's listener to have bound its socket
         * (marker file), then connect - avoids a tight connect-retry storm
         * against a socket path that doesn't exist yet. */
        while (access(readyPath, F_OK) != 0 && timeout > Sys_GetTimeInMs())
        {
            struct timespec ts = { 0, 10 * 1000000L }; /* 10ms */
            nanosleep(&ts, NULL);
        }

        struct sockaddr_un addr;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        strncpy(addr.sun_path, sockPath, sizeof(addr.sun_path) - 1);

        do
        {
            fd = socket(AF_UNIX, SOCK_STREAM, 0);
            if (fd < 0) { break; }

            if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) == 0)
            {
                break;
            }

            close(fd);
            fd = -1;

            struct timespec ts = { 0, 20 * 1000000L }; /* 20ms */
            nanosleep(&ts, NULL);

        } while (timeout > Sys_GetTimeInMs());

        if (fd < 0)
        {
            LOG_ERROR("[IPC] Timed out connecting to destination %d after %ums", destinationID, sysSettings.handshakeTimeoutMs);
            return SysStatus_IPC_DestinationNotHaveMessageBox;
        }

        sysSettings.ipcClientSocket[destinationID] = fd;
    }

    {
        uint8_t* allInOneMem;
        uint32_t totalLen = sizeof(header) + messageLength;
        allInOneMem = (uint8_t*)malloc(totalLen);
        if (allInOneMem == NULL)
        {
            return SysStatus_Fail;
        }

        memcpy(allInOneMem, &header, sizeof(header));
        memcpy(&allInOneMem[sizeof(header)], message, messageLength);

        uint32_t totalWritten = 0;
        while (totalWritten < totalLen)
        {
            ssize_t written = write(sysSettings.ipcClientSocket[destinationID],
                                     allInOneMem + totalWritten,
                                     totalLen - totalWritten);
            if (written < 0)
            {
                if (errno == EINTR) { continue; }
                free(allInOneMem);
                return SysStatus_Fail;
            }
            totalWritten += (uint32_t)written;
        }

        free(allInOneMem);

        if (totalWritten != totalLen)
        {
            return SysStatus_Fail;
        }
    }

    *sequenceNo = ++sysSettings.ipcSequenceNo;

    return SysStatus_Success;
}

SysStatus Sys_SendMessageByName(char destinationName[SYS_IPC_MAX_NAME_LENGTH], uint8_t* message, uint32_t len, uint32_t* sequenceNo)
{
    (void)destinationName;
    return Sys_SendMessage(0, message, len, sequenceNo);
}

SysStatus Sys_ReceiveMessage(uint8_t* senderID, uint8_t* message, uint32_t len, uint32_t* sequenceNo)
{
    IPCPackage* recvPackage;
    uint32_t recvPayLoadLen;

    if (!sysSettings.flags.messageBoxInitialised)
    {
        return SysStatus_NotInitialised;
    }

    if (ipcBuffer.receivedLen < sizeof(IPCPackageHeader))
    {
        return SysStatus_IPC_MessageBoxEmpty;
    }

    recvPayLoadLen = ipcBuffer.receivedLen - sizeof(IPCPackageHeader);

    if (ipcBuffer.readOffset + len > recvPayLoadLen)
    {
        len = recvPayLoadLen - ipcBuffer.readOffset;
    }

    recvPackage = (IPCPackage*)ipcBuffer.readBuffer;

    memcpy(message, &recvPackage->payload[ipcBuffer.readOffset], len);
    ipcBuffer.readOffset += len;

    *sequenceNo = sysSettings.ipcSequenceNo;

    if (ipcBuffer.readOffset == recvPackage->header.length)
    {
        ipcBuffer.readOffset = 0;
        ipcBuffer.receivedLen = 0;

        sysSettings.ipcSequenceNo++;
    }

    *senderID = (uint8_t)recvPackage->header.senderID;

    return SysStatus_Success;
}

SysStatus Sys_ReceiveMessageByName(char senderIDName[SYS_IPC_MAX_NAME_LENGTH], uint8_t* message, uint32_t len, uint32_t* sequenceNo)
{
    uint8_t senderID;
    SysStatus retVal;

    if (!sysSettings.flags.messageBoxInitialised)
    {
        return SysStatus_NotInitialised;
    }

    retVal = Sys_ReceiveMessage(&senderID, message, len, sequenceNo);

    if (retVal == SysStatus_Success)
    {
        snprintf(senderIDName, SYS_IPC_MAX_NAME_LENGTH, "Exec%d", (int)senderID);
    }

    return retVal;
}

SysStatus Sys_IsMessageReceived(bool* isReceived, uint32_t* messageLen, uint32_t* sequenceNo)
{
    if (!sysSettings.flags.messageBoxInitialised)
    {
        return SysStatus_NotInitialised;
    }

    *isReceived = ipcBuffer.receivedLen > sizeof(IPCPackageHeader);
    if (*isReceived)
    {
        *messageLen = (ipcBuffer.receivedLen - sizeof(IPCPackageHeader)) - ipcBuffer.readOffset;
        *sequenceNo = sysSettings.ipcSequenceNo;
    }

    return SysStatus_Success;
}

SysStatus uService_Initialise(const char* name, uint32_t* uServiceHandle)
{
    (void)name;

    *uServiceHandle = 0;

    sysSettings.flags.ucInitialised = true;

    return SysStatus_Success;
}

SysStatus uService_RequestBlocker(uint32_t uServiceHandle, uServicePackage* request, uServicePackage* response, uint32_t timeoutInMs)
{
    SysStatus retVal;
    bool messageReceived;
    uint32_t messageLen;
    uint32_t timeout;
    uint32_t sequenceNo; (void)sequenceNo;

    if (uServiceHandle >= SYS_MICROSEVICE_MAX_HANDLE ||
        !sysSettings.flags.ucInitialised)
    {
        return SysStatus_NotFound;
    }

    timeout = (uint32_t)Sys_GetTimeInMs() + timeoutInMs;

    retVal = Sys_SendMessage((uint8_t)uServiceHandle, (uint8_t*)request, request->header.length, &sequenceNo);
    if (retVal != SysStatus_Success)
    {
        return retVal;
    }

    do
    {
        (void)Sys_IsMessageReceived(&messageReceived, &messageLen, &sequenceNo);

        if (messageReceived && messageLen > 0)
        {
            uint8_t senderID; (void)senderID;

            (void)Sys_ReceiveMessage(&senderID, (uint8_t*)response, messageLen, &sequenceNo);

            if (response->header.operation != request->header.operation)
            {
                continue;
            }

            break;
        }

        if (timeout < (uint32_t)Sys_GetTimeInMs())
        {
            retVal = SysStatus_Timeout;
            break;
        }

        /* Small yield to avoid a hot spin-loop while polling for the reply */
        sched_yield();

    } while (true);

    return retVal;
}

SysStatus Sys_TLSGetSocket(int32_t* socket, int32_t* status)
{
    uint32_t index;

    if ((socket == NULL) || (status == NULL))
    {
        return SysStatus_InvalidParameter;
    }

#if defined(SIM_USE_MBEDTLS) && (SIM_USE_MBEDTLS != 0)
    for (index = 0; index < (sizeof(tlsSessions) / sizeof(tlsSessions[0])); index++)
    {
        if (!tlsSessions[index].inUse)
        {
            memset(&tlsSessions[index], 0, sizeof(tlsSessions[index]));
            tlsSessions[index].inUse = 1U;
            tlsSessions[index].fd = -1;
            tlsSessions[index].lastStatus = 0;

            mbedtls_net_init(&tlsSessions[index].net);
            mbedtls_ssl_init(&tlsSessions[index].ssl);
            mbedtls_ssl_config_init(&tlsSessions[index].conf);
            mbedtls_x509_crt_init(&tlsSessions[index].caCert);
            mbedtls_x509_crt_init(&tlsSessions[index].clientCert);
            mbedtls_pk_init(&tlsSessions[index].privateKey);
            mbedtls_entropy_init(&tlsSessions[index].entropy);
            mbedtls_ctr_drbg_init(&tlsSessions[index].ctrDrbg);

            *socket = (int32_t)(index + 1);
            *status = 0;
            return SysStatus_Success;
        }
    }
#endif

    *socket = SYS_UNIVERSAL_RES_TLS_INVALID_SOCKET;
    *status = -1;
    return SysStatus_NoSlotAvailable;
}

SysStatus Sys_TLSConnect(int32_t socket,
                         SysUniversalResourceCredentials* rootCert,
                         SysUniversalResourceCredentials* deviceCert,
                         SysUniversalResourceCredentials* privateKey,
                         const char* url, uint16_t urlLen, uint16_t port, uint32_t timeout,
                         int32_t* status)
{
#if defined(SIM_USE_MBEDTLS) && (SIM_USE_MBEDTLS != 0)
    char host[256];
    char service[16];
    char rootCertFile[9];
    char deviceCertFile[9];
    char privateKeyFile[9];
    char rootCertPath[PATH_MAX];
    char deviceCertPath[PATH_MAX];
    char privateKeyPath[PATH_MAX];
    SimTLSSession* session;
    static bool psa_crypto_initialised = false;

    (void)timeout;

    if (!psa_crypto_initialised)
    {
        psa_status_t psaStatus = psa_crypto_init();
        if (psaStatus != PSA_SUCCESS)
        {
            *status = (int32_t)psaStatus;
            return SysStatus_Fail;
        }
        psa_crypto_initialised = true;
    }

    psa_crypto_init();

    if ((status == NULL) || (url == NULL) || (rootCert == NULL) ||
        (deviceCert == NULL) || (privateKey == NULL))
    {
        return SysStatus_InvalidParameter;
    }

    session = GetTlsSession(socket);
    if (session == NULL)
    {
        *status = -1;
        return SysStatus_InvalidParameter;
    }

    if (urlLen >= sizeof(host))
    {
        urlLen = (uint16_t)(sizeof(host) - 1U);
    }

    memcpy(host, url, urlLen);
    host[urlLen] = '\0';
    snprintf(service, sizeof(service), "%u", (unsigned int)(port != 0U ? port : 443U));
    snprintf(rootCertFile, sizeof(rootCertFile), "%08X", rootCert->context.rootParam.tag);
    snprintf(deviceCertFile, sizeof(deviceCertFile), "%08X", deviceCert->context.rootParam.tag);
    snprintf(privateKeyFile, sizeof(privateKeyFile), "%08X", privateKey->context.rootParam.tag);
    ResolveCredentialFilePath(rootCertFile, rootCertPath, sizeof(rootCertPath));
    ResolveCredentialFilePath(deviceCertFile, deviceCertPath, sizeof(deviceCertPath));
    ResolveCredentialFilePath(privateKeyFile, privateKeyPath, sizeof(privateKeyPath));

    {
        int ret;
        struct addrinfo hints;
        struct addrinfo* result = NULL;

        if (session->fd >= 0)
        {
            close(session->fd);
            session->fd = -1;
        }

        memset(&hints, 0, sizeof(hints));
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_family = AF_UNSPEC;

        ret = getaddrinfo(host, service, &hints, &result);
        if (ret != 0)
        {
            *status = (int32_t)ret;
            session->lastStatus = (int32_t)ret;
            return SysStatus_InvalidParameter;
        }

        ret = mbedtls_ctr_drbg_seed(&session->ctrDrbg,
                                    mbedtls_entropy_func,
                                    &session->entropy,
                                    (const unsigned char*)"sim_tls",
                                    8U);
        if (ret != 0)
        {
            freeaddrinfo(result);
            *status = ret;
            session->lastStatus = ret;
            return SysStatus_Fail;
        }

        ret = mbedtls_ssl_config_defaults(&session->conf,
                                           MBEDTLS_SSL_IS_CLIENT,
                                           MBEDTLS_SSL_TRANSPORT_STREAM,
                                           MBEDTLS_SSL_PRESET_DEFAULT);
        if (ret != 0)
        {
            freeaddrinfo(result);
            *status = ret;
            session->lastStatus = ret;
            return SysStatus_Fail;
        }

        ret = mbedtls_x509_crt_parse_file(&session->caCert, rootCertPath);
        if (ret != 0)
        {
            printf("Failed to parse root cert file %s (resolved: %s): -0x%04X\n", rootCertFile, rootCertPath, -ret);
            freeaddrinfo(result);
            *status = ret;
            session->lastStatus = ret;
            return SysStatus_Fail;
        }

        ret = mbedtls_x509_crt_parse_file(&session->clientCert, deviceCertPath);
        if (ret != 0)
        {
            printf("Failed to parse device cert file %s (resolved: %s): -0x%04X\n", deviceCertFile, deviceCertPath, -ret);
            freeaddrinfo(result);
            *status = ret;
            session->lastStatus = ret;
            return SysStatus_Fail;
        }

        ret = mbedtls_pk_parse_keyfile(&session->privateKey,
                                       privateKeyPath,
                                       NULL,
                                       mbedtls_ctr_drbg_random,
                                       &session->ctrDrbg);
        if (ret != 0)
        {
            printf("Failed to parse private key file %s (resolved: %s): -0x%04X\n", privateKeyFile, privateKeyPath, -ret);
            freeaddrinfo(result);
            *status = ret;
            session->lastStatus = ret;
            return SysStatus_Fail;
        }

        mbedtls_ssl_conf_ca_chain(&session->conf, &session->caCert, NULL);
        ret = mbedtls_ssl_conf_own_cert(&session->conf, &session->clientCert, &session->privateKey);
        if (ret != 0)
        {
            freeaddrinfo(result);
            *status = ret;
            session->lastStatus = ret;
            return SysStatus_Fail;
        }

        mbedtls_ssl_conf_authmode(&session->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_conf_rng(&session->conf, mbedtls_ctr_drbg_random, &session->ctrDrbg);

        mbedtls_ssl_conf_max_tls_version(&session->conf, MBEDTLS_SSL_VERSION_TLS1_2);
        ret = mbedtls_ssl_setup(&session->ssl, &session->conf);
        if (ret != 0)
        {
            freeaddrinfo(result);
            *status = ret;
            session->lastStatus = ret;
            return SysStatus_Fail;
        }

        ret = mbedtls_ssl_set_hostname(&session->ssl, host);
        if (ret != 0)
        {
            freeaddrinfo(result);
            *status = ret;
            session->lastStatus = ret;
            return SysStatus_Fail;
        }

        ret = mbedtls_net_connect(&session->net, host, service, MBEDTLS_NET_PROTO_TCP);
        if (ret != 0)
        {
            freeaddrinfo(result);
            *status = ret;
            session->lastStatus = ret;
            return SysStatus_Fail;
        }

        session->fd = session->net.fd;
        mbedtls_ssl_set_bio(&session->ssl, &session->net,
                            mbedtls_net_send, mbedtls_net_recv, mbedtls_net_recv_timeout);

        while ((ret = mbedtls_ssl_handshake(&session->ssl)) != 0)
        {
            if ((ret != MBEDTLS_ERR_SSL_WANT_READ) && (ret != MBEDTLS_ERR_SSL_WANT_WRITE))
            {
                freeaddrinfo(result);
                *status = ret;
                session->lastStatus = ret;
                return SysStatus_Fail;
            }
        }

        freeaddrinfo(result);
        *status = 0;
        session->lastStatus = 0;
        return SysStatus_Success;
    }
#else
    (void)socket; (void)rootCert; (void)deviceCert; (void)privateKey;
    (void)url; (void)urlLen; (void)port; (void)timeout; (void)status;
    return SysStatus_NotSupported;
#endif
}

SysStatus Sys_TLSClose(int32_t socket, int32_t* status)
{
#if defined(SIM_USE_MBEDTLS) && (SIM_USE_MBEDTLS != 0)
    SimTLSSession* session;

    if (status == NULL)
    {
        return SysStatus_InvalidParameter;
    }

    session = GetTlsSession(socket);
    if (session == NULL)
    {
        *status = -1;
        return SysStatus_InvalidParameter;
    }

    if (session->inUse)
    {

        if (SIM_MBEDTLS_SSL_CONFIG_PTR(&session->ssl) != NULL)
        {
            (void)mbedtls_ssl_close_notify(&session->ssl);
        }
        mbedtls_ssl_free(&session->ssl);
        mbedtls_ssl_config_free(&session->conf);
        mbedtls_pk_free(&session->privateKey);
        mbedtls_x509_crt_free(&session->clientCert);
        mbedtls_x509_crt_free(&session->caCert);
        mbedtls_ctr_drbg_free(&session->ctrDrbg);
        mbedtls_entropy_free(&session->entropy);
        mbedtls_net_free(&session->net);


        if (session->fd >= 0)
        {
            close(session->fd);
        }

        memset(session, 0, sizeof(*session));
    }

    *status = 0;
    return SysStatus_Success;
#else
    (void)socket; (void)status;
    return SysStatus_NotSupported;
#endif
}

SysStatus Sys_TLSWrite(int32_t socket, const uint8_t* buffer, uint32_t len, uint32_t* writtenLen, int32_t* status)
{
#if defined(SIM_USE_MBEDTLS)
    SimTLSSession* session = GetTlsSession(socket);
    int ret;

    if ((session == NULL) || (buffer == NULL) || (writtenLen == NULL) || (status == NULL))
    {
        return SysStatus_InvalidParameter;
    }

    ret = mbedtls_ssl_write(&session->ssl, buffer, len);
    if (ret < 0)
    {
        *writtenLen = 0U;
        *status = ret;
        session->lastStatus = ret;
        return SysStatus_Fail;
    }

    *writtenLen = (uint32_t)ret;
    *status = 0;
    session->lastStatus = 0;
    return SysStatus_Success;
#else
    (void)socket; (void)buffer; (void)len; (void)writtenLen; (void)status;
    return SysStatus_NotSupported;
#endif
}

SysStatus Sys_TLSRead(int32_t socket, uint8_t* buffer, uint32_t len, uint32_t* readLen, int32_t* status)
{
#if defined(SIM_USE_MBEDTLS)
    SimTLSSession* session = GetTlsSession(socket);
    int ret;

    if ((session == NULL) || (buffer == NULL) || (readLen == NULL) || (status == NULL))
    {
        return SysStatus_InvalidParameter;
    }

    ret = mbedtls_ssl_read(&session->ssl, buffer, len);
    if (ret < 0)
    {
        *readLen = 0U;
        *status = ret;
        session->lastStatus = ret;
        return SysStatus_Fail;
    }

    *readLen = (uint32_t)ret;
    *status = 0;
    session->lastStatus = 0;
    return SysStatus_Success;
#else
    (void)socket; (void)buffer; (void)len; (void)readLen; (void)status;
    return SysStatus_NotSupported;
#endif
}

SysStatus Sys_TLSPeriodic(void)
{
#if defined(SIM_USE_MBEDTLS)
    return SysStatus_Success;
#else
    return SysStatus_NotSupported;
#endif
}

/*
 * NV Storage APIs provided by the eMR ("NV Storage" Universal Resource).
 */
PRIVATE SysStatus NVStorage_WritePattern(int fd, uint32_t offset, uint32_t length, uint8_t value)
{
    uint8_t block[256];
    uint32_t remaining = length;

    memset(block, value, sizeof(block));

    while (remaining > 0U)
    {
        size_t chunk = (remaining > (uint32_t)sizeof(block)) ? sizeof(block) : (size_t)remaining;
        ssize_t n = pwrite(fd, block, chunk, (off_t)offset);

        if (n < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return SysStatus_Fail;
        }

        if (n == 0)
        {
            return SysStatus_Fail;
        }

        offset += (uint32_t)n;
        remaining -= (uint32_t)n;
    }

    return SysStatus_Success;
}

PRIVATE bool NVStorage_IsRangeValid(uint32_t offset, uint32_t length)
{
    if (offset > SIM_NVSTORAGE_DEFAULT_SIZE)
    {
        return false;
    }

    if (length > (SIM_NVSTORAGE_DEFAULT_SIZE - offset))
    {
        return false;
    }

    return true;
}

PRIVATE SysStatus NVStorage_OpenOrCreate(int* fdOut)
{
    int fd;

    if (fdOut == NULL)
    {
        return SysStatus_InvalidParameter;
    }

    if (access(SIM_NVSTORAGE_FILE_PATH, F_OK) != 0)
    {
        fd = open(SIM_NVSTORAGE_FILE_PATH, O_RDWR | O_CREAT | O_TRUNC, 0644);
        if (fd < 0)
        {
            return SysStatus_Fail;
        }

        if (ftruncate(fd, (off_t)SIM_NVSTORAGE_DEFAULT_SIZE) != 0)
        {
            close(fd);
            return SysStatus_Fail;
        }

        if (NVStorage_WritePattern(fd, 0U, SIM_NVSTORAGE_DEFAULT_SIZE, 0xFFU) != SysStatus_Success)
        {
            close(fd);
            return SysStatus_Fail;
        }

        *fdOut = fd;
        return SysStatus_Success;
    }

    fd = open(SIM_NVSTORAGE_FILE_PATH, O_RDWR);
    if (fd < 0)
    {
        return SysStatus_Fail;
    }

    {
        off_t fileSize = lseek(fd, 0, SEEK_END);
        if (fileSize != (off_t)SIM_NVSTORAGE_DEFAULT_SIZE)
        {
            close(fd);
            return SysStatus_Fail;
        }
    }

    *fdOut = fd;
    return SysStatus_Success;
}

SysStatus Sys_NVStorageGetSize(uint32_t* storageSize)
{
    int fd;
    SysStatus retVal;

    if (storageSize == NULL)
    {
        return SysStatus_InvalidParameter;
    }

    retVal = NVStorage_OpenOrCreate(&fd);
    if (retVal != SysStatus_Success)
    {
        return retVal;
    }

    close(fd);
    *storageSize = SIM_NVSTORAGE_DEFAULT_SIZE;

    return SysStatus_Success;
}

SysStatus Sys_NVStorageRead(uint32_t offset, uint32_t length, uint8_t* buffer)
{
    int fd;
    uint32_t totalRead = 0;
    SysStatus retVal;

    if ((length > 0U) && (buffer == NULL))
    {
        return SysStatus_InvalidParameter;
    }

    if (!NVStorage_IsRangeValid(offset, length))
    {
        return SysStatus_InvalidParameter;
    }

    retVal = NVStorage_OpenOrCreate(&fd);
    if (retVal != SysStatus_Success)
    {
        return retVal;
    }

    while (totalRead < length)
    {
        ssize_t n = pread(fd,
                          &buffer[totalRead],
                          (size_t)(length - totalRead),
                          (off_t)(offset + totalRead));

        if (n < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            close(fd);
            return SysStatus_Fail;
        }

        if (n == 0)
        {
            close(fd);
            return SysStatus_Fail;
        }

        totalRead += (uint32_t)n;
    }

    close(fd);
    return SysStatus_Success;
}

SysStatus Sys_NVStorageWrite(uint32_t offset, uint32_t length, uint8_t* buffer)
{
    int fd;
    uint32_t totalWritten = 0;
    SysStatus retVal;

    if ((length > 0U) && (buffer == NULL))
    {
        return SysStatus_InvalidParameter;
    }

    if (!NVStorage_IsRangeValid(offset, length))
    {
        return SysStatus_InvalidParameter;
    }

    retVal = NVStorage_OpenOrCreate(&fd);
    if (retVal != SysStatus_Success)
    {
        return retVal;
    }

    while (totalWritten < length)
    {
        ssize_t n = pwrite(fd,
                           &buffer[totalWritten],
                           (size_t)(length - totalWritten),
                           (off_t)(offset + totalWritten));

        if (n < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            close(fd);
            return SysStatus_Fail;
        }

        if (n == 0)
        {
            close(fd);
            return SysStatus_Fail;
        }

        totalWritten += (uint32_t)n;
    }

    close(fd);
    return SysStatus_Success;
}

SysStatus Sys_NVStorageErase(uint32_t offset, uint32_t length)
{
    int fd;
    SysStatus retVal;

    if (!NVStorage_IsRangeValid(offset, length))
    {
        return SysStatus_InvalidParameter;
    }

    retVal = NVStorage_OpenOrCreate(&fd);
    if (retVal != SysStatus_Success)
    {
        return retVal;
    }

    retVal = NVStorage_WritePattern(fd, offset, length, 0xFFU);
    close(fd);

    if (retVal != SysStatus_Success)
    {
        return SysStatus_Fail;
    }

    return SysStatus_Success;
}

SysStatus Sys_NVStorageClear(void)
{
    int fd;
    SysStatus retVal;

    retVal = NVStorage_OpenOrCreate(&fd);
    if (retVal != SysStatus_Success)
    {
        return retVal;
    }

    retVal = NVStorage_WritePattern(fd, 0U, SIM_NVSTORAGE_DEFAULT_SIZE, 0xFFU);
    close(fd);

    if (retVal != SysStatus_Success)
    {
        return SysStatus_Fail;
    }

    return SysStatus_Success;
}

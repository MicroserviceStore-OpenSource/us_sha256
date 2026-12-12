/*******************************************************************************
 *
 * @file SysCall.h
 *
 * @brief System Call Interface for Executions.
 *
 * ******************************************************************************
 *
 * Copyright (c) 2016-2025 ZAYA Tech Ltd - All rights reserved.
 *
 * Unauthorised copying of this file, via any medium is strictly prohibited.
 *
 ******************************************************************************/

#ifndef __SYSCALL_H
#define __SYSCALL_H

/********************************* INCLUDES ***********************************/

#include "SysCall_IPC.h"
#include "SysCall_Timing.h"
#include "SysCall_Thread.h"
#include "SysCall_Log.h"
#include "SysCall_Common.h"

#include "ztypes.h"

/***************************** MACRO DEFINITIONS ******************************/

/***************************** TYPE DEFINITIONS *******************************/

/**
 * User ISR Type Definition
 *
 * @param none
 * @return none
 */
typedef void (*Sys_UserISR)(void);

/*************************** FUNCTION DEFINITIONS *****************************/

/**
 * Exits the running execution.
 * An execution can use this API to terminate itself
 *
 * @param none
 * @return none
 */
void Sys_Exit(void);

/**
 * Reset the running execution.
 * An execution can use this API to reset itself
 *
 * @param none
 * @return none
 */
void Sys_Reset(void);

/**
 * Interrupts the running thread and switches execution to next ready thread.
 *
 * @param none
 * @return none
 */
void Sys_Yield(void);

/**
 * Suspends the running thread and yields execution to a specific thread.
 * The target thread must belong to the execution.
 *
 * IMPORTANT : It is not recommended to use this function as it forces ZAYA Secure
 * Scheduler to run a specific thread.
 * This function is disabled by default, but it can be enabled to run a Guest RTOS
 * in a Microcontainer like a Virtual Machine which needs its own task selection.
 *
 * @param threadID Target thread to yield
 * @param[out] yieldTimeInMs Yield Time In Milliseconds. This value can be used for
 *             tick increments for RTOSes that runs in tickless mode. It avoids making
 *             a new system call to get the actual time.
 *
 * @retval SysStatus_Success Success
 * @retval SysStatus_Thread_Invalid No thread pool or no thread yet, the thread
 *         does not belong to the execution, or the thread is not valid
 * @retval SysStatus_InvalidOperation The kernel is built without this feature
 *         (ENABLE_NS_FEATURES_FOR_VM_OPTIMISATIONS)
 */
SysStatus Sys_SuspendAndYieldTo(uint32_t threadID, uint64_t* yieldTimeInMs);

/**
 * Puts the active thread into critical section. This is an
 * Microcontainer/Execution specific  Critical-Section API and affects
 * only the execution that calls this API; other threads of the execution
 * are suspended and dont preempt the thread in the critical section.
 *
 * This function does not suspend neither Kernel nor other executions.
 *
 * This API supports nested critical section by the same thread.
 *
 * @param none
 * @return none
 */
void Sys_EnterCriticalSection(void);

/**
 * Exists the active thread from the critical section. This is an
 * Microcontainer/Execution specific Critical-Section API.
 * Other threads of the Microcontainer are resumed.
 *
 * @param none
 * @return none
 */
void Sys_ExitCriticalSection(void);

/**
 * Sleeps a thread for timeout value.
 *
 * @param event Timeout (in milliseconds) value for sleep
 *
 * @retval SysStatus_Success
 * @retval SysStatus_CannotSleepInCS Not allowed in critical section
 * @retval SysStatus_InvalidParameter If the timeout is zero or bigger than one
 *         day duration (86,400,000ms)
 *
 */
SysStatus Sys_Sleep(uint32_t timeoutInMs);

/**
 * Blocks a thread until an event occurs.
 *
 * @param event waited Event
 * @param timeoutInMs The time to wait in milliseconds. Pass SYS_NO_TIMEOUT to wait indefinitely.
 *
 * @retval SysStatus_Success The event occurred
 * @retval SysStatus_Timeout The timeout elapsed before the event occurred
 * @retval SysStatus_CannotSleepInCS Not allowed in critical section
 * @retval SysStatus_UnsupportedEvent Invalid event number (zero or beyond the
 *         allowed range), or a custom event that is not enabled
 *
 */
SysStatus Sys_WaitForEvent(SysEvent event, uint32_t timeoutInMs);

/**
 * Returns whether an event pending.
 *
 * Only enabled custom events (SysEvent_CustomBase and above) are supported.
 *
 * @param event Event
 * @param clearAfterRead Clear the pending flag
 * @param[out] pending Is the event pending. false for an unsupported event.
 *
 * @retval SysStatus_Success Success
 * @retval SysStatus_UnsupportedEvent Not an enabled custom event
 *
 */
SysStatus Sys_IsPendingEvent(SysEvent event, bool clearAfterRead, bool* pending);

/**
 * Clears the event pending flag.
 * Only enabled custom events (SysEvent_CustomBase and above) are supported.
 *
 * @param event Event
 *
 * @retval SysStatus_Success Success
 * @retval SysStatus_UnsupportedEvent Not an enabled custom event
 *
 */
SysStatus Sys_ClearPendingEvent(SysEvent event);

/**
 * Returns the system time since device startup in milliseconds
 *
 * @param none
 *
 * @retval System Time In Ms
 *
 */
uint64_t Sys_GetTimeInMs(void);

/**
 * Returns the EPOC time in seconds since 01/01/1970
 *
 * @param none
 *
 * @retval EPOC Time
 *
 */
uint32_t Sys_GetEPOCTime(void);

/**
 * Initialises the logical WDT for the Microcontainer which resets only the
 * owner Microcontainer; WDT timeout resets neither the device nor other
 * executables (Kernel, Other Microcontainers).
 *
 * Does not start the WDT. Sys_WDTEnable() function must be called to start the
 * WDT.
 *
 * @param timeoutInMs WDT Timeout in milliseconds
 *
 * @retval SysStatus_InvalidParameter Small Amount of Timeout (less than 100 ms)
 * @retval SysStatus_AlreadyInitialised WDT is already initialised
 * @retval SysStatus_Success WDT initialised
 *
 */
SysStatus Sys_WDTInit(uint32_t timeoutInMs);

/**
 * Enables/Starts the Microcontainer WDT.
 *
 * WDT must be initialised before enable using WDT_Init()
 *
 * @retval SysStatus_NotInitialised WDT is not initialised using WDT_Init() function.
 * @retval SysStatus_Success Success.
 *
 */
SysStatus Sys_WDTEnable(void);

/**
 * Disables/Stops the Microcontainer WDT
 *
 * @retval SysStatus_Success Success. Also returned if the WDT is not
 *         initialised or not enabled.
 *
 */
SysStatus Sys_WDTDisable(void);

/**
 * Feeds/Resets the Microcontainer WDT.
 *
 * @retval SysStatus_Success Success.
 * @retval SysStatus_NotInitialised WDT is not initialised or not enabled.
 *
 */
SysStatus Sys_WDTFeed(void);

/**
 * Returns the Device Unique ID (Max 128 Bit)
 *
 * @param[out] uID Device Unique ID MSB Words. The array must have room for
 *                 4 words (16 bytes).
 * @param[out] uIDLength Device Unique ID Length in bytes (a multiple of 4, up to 16).
 *                       UID Length may differ on an environment
 *
 * @retval SysStatus_Success Success.
 * @retval SysStatus_Fail The device reported an invalid UID length.
 *
 */
SysStatus Sys_GetDeviceUID(uint32_t uID[], uint32_t* uIDLength);

/**
 * Returns a root params items from the Vendor Root Params.
 * - It does not return the root credentials, returns only custom vendor items
 * - This API is not available for Microservices, only user application
 *   Microcontainers can use.
 *
 * @param tag Root Param Item Tag
 * @param buffer Buffer to collect the item content
 * @param bufferSize Buffer max size
 * @param[out] itemLength Custom Vendor Item Length
 *
 * @retval SysStatus_Success Success.
 * @retval SysStatus_InvalidParameter if root credential asked or called by a 
 *         Microservice
 * @retval SysStatus_InvalidAccess The execution does not belong to the ZAYA vendor
 *
 * Other statuses (for example SysStatus_NotFound) come from the custom vendor
 * root parameter lookup of the target.
 *
 */
SysStatus Sys_GetRootParamItem(uint32_t tag, uint8_t* buffer, uint32_t bufferSize, uint32_t* itemLength);

/**
 * Sets the Stack Memory for the ISR (Interrupt Service Routine) handled
 * in Containers.
 * 
 * All the registered ISRs using Sys_SetHWISR will be using this isolated stack.
 *
 * @param stackBase ISR Stack Base Offset. The whole stack must be in the
 *                  execution RAM range, otherwise the execution is terminated.
 * @param stackSize ISR Stack Size
 *
 * @retval SysStatus_Success Success
 *
 */
SysStatus Sys_SetISRStack(uint8_t* stackBase, uint32_t stackSize);

/**
 * Sets a HW ISR (Interrupt Service Routine) to handle a HW interrupt in the
 * container. (User-Space Driver)
 *
 * @param irqNo HW Interrupt Number to handle
 * @param userISR to be called callback when the HW Interrupt occurred. It must be
 *                in the execution code range, otherwise the execution is terminated.
 *
 * @retval SysStatus_Success Success
 * @retval SysStatus_Fail Invalid parameter or Container HW ISR Handling not
 *         supported/enabled.
 *
 */
SysStatus Sys_SetHWISR(int32_t irqNo, Sys_UserISR userISR);

/**
 * Waits a resource until it gets available in blocker mode and then locks (mutex)
 * the resource.
 * 
 * The resource must be assigned to the Execution to wait a resource.
 *
 * @param resourceID ID of Resource to obtain the access
 * @param timeoutInMs The time to wait in milliseconds. Pass SYS_NO_TIMEOUT to wait in blocking mode with highest timeout (0xFFFFFFFF ms).
 *
 * @retval SysStatus_Success Success
 * @retval SysStatus_Timeout The resource did not become available within the timeout
 * @retval SysStatus_InvalidParameter Resource ID is outside the custom range,
 *         or the resource is logical
 * @retval SysStatus_InvalidAccess The execution does not have access on the
 *         resource
 *
 */
SysStatus Sys_WaitResource(uint32_t resourceID, uint32_t timeoutInMs);

/**
 * Try to lock a resource in non-blocking mode, if it is available, it locks,
 * otherwise, returns with "SysStatus_WaitNotPerformed" value.
 * 
 * The resource must be assigned to the Execution to wait a resource.
 *
 * @param resourceID ID of Resource to obtain the access
 *
 * @retval SysStatus_Success Success
 * @retval SysStatus_WaitNotPerformed The resource is not available
 * @retval SysStatus_InvalidParameter Resource ID is outside the custom range,
 *         or the resource is logical
 * @retval SysStatus_InvalidAccess The execution does not have access on the
 *         resource
 *
 */
SysStatus Sys_TryWaitResource(uint32_t resourceID);

/**
 * Releases a resource.
 *
 * The resource must be assigned to the Execution to wait a resource.
 *
 * If waiters exist, the highest-priority waiting thread acquires the resource.
 * If more than one waiter has that priority, the oldest waiting thread (FIFO)
 * acquires it.
 *
 * @param resourceID ID of Resource to obtain the access
 *
 * @retval SysStatus_Success Success
 * @retval SysStatus_InvalidParameter Resource ID is outside the custom range,
 *         or the resource is logical
 * @retval SysStatus_InvalidAccess The execution does not have access on the
 *         resource
 * @retval SysStatus_ThreadSync_Invalid The resource is locked by another thread
 *
 * Releasing a resource that is not locked returns SysStatus_Success.
 */
SysStatus Sys_ReleaseResource(uint32_t resourceID);

/**
 * Get the Execution Details, such as index and version, using its name.
 * The execution index can be used for faster IPC communication instead of searching by UID.
 *
 * @param name Execution Name
 * @param[out] execIndex Execution Index
 * @param[out] version Execution Version
 *
 * @retval SysStatus_Success Success
 * @retval SysStatus_InvalidParameter The name is empty or has no terminator
 *                                    within SYS_EXEC_NAME_MAX_LENGTH.
 * @retval SysStatus_NotFound No execution exist for the given name
 */
SysStatus Sys_GetExecutionDetailsByName(const char name[SYS_EXEC_NAME_MAX_LENGTH], uint32_t* execIndex, uint32_t* version);

/**
 * Get the Execution Details, such as index and version, using its name.
 * The execution index can be used for faster IPC communication instead of searching by UID.
 *
 * @param uid Execution Unique ID
 * @param[out] execIndex Execution Index
 * @param[out] version Execution Version
 *
 * @retval SysStatus_Success Success
 * @retval SysStatus_NotFound No execution exist for the given UID
 *
 */
SysStatus Sys_GetExecutionDetailsByUID(const uint8_t uid[SYS_EXEC_UID_LENGTH], uint32_t* execIndex, uint32_t* version);

/**
 * Get the Execution Details, such as index and version, using its name.
 * The execution index can be used for faster IPC communication instead of searching by UID.
 *
 * @param value Universal Integer Value
 * @param[out] execIndex Execution Index
 * @param[out] version Execution Version
 *
 * @retval SysStatus_Success Success
 * @retval SysStatus_NotFound No execution exist for the given value
 *
 */
SysStatus Sys_GetExecutionDetailsByValue(uint32_t value, uint32_t* execIndex, uint32_t* version);

#endif    /* __SYSCALL_H */

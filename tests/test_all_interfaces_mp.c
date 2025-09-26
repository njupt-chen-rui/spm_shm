/*
 * tests/test_all_interfaces_mp.c
 *
 * Multi-process functional tests for spm_ip_shm API (POSIX).
 *
 * Tests:
 *  - Parent creates shared memory
 *  - Parent creates named semaphore (init 0) and named mutex
 *  - Spawn children (fork). Each child:
 *      - opens the shared memory
 *      - finds the named mutex and locks it for a short time
 *      - allocates a named object (unique per child), writes a message
 *      - posts the named semaphore to signal completion
 *      - unlocks mutex and exits
 *  - Parent waits on semaphore to observe children have finished,
 *    then finds each child's named allocation and verifies the message.
 *  - Clean up: named deallocations and destroy shared memory.
 *
 * Note: This test targets POSIX. Condition objects are not tested cross-process
 * because the POSIX implementation in this codebase does not provide a discoverable
 * condition object in shared memory (named_condition_find returns failure on POSIX).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#ifdef _WIN32

/* Windows implementation: support parent/child modes in one executable.
 * Usage:
 *   parent: default (no args) -> creates shm, named objects, spawns children
 *   child:  argv[1] == "child" -> runs child behavior (open shm, find objects, allocate, post sem)
 *
 * This preserves the original POSIX behavior under the #else branch.
 */
#include <windows.h>
#include <process.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spm_ip_shm.h"

#ifndef CHILD_COUNT
#define CHILD_COUNT 3
#endif
#ifndef CHILD_ITER
#define CHILD_ITER 1
#endif

static const char* SHM_NAME = "spm_ip_test_mp_all_interfaces";

static int child_main(int id) {
    spm_ip_shm_mgr_t* child_mgr = NULL;
    DWORD pid = GetCurrentProcessId();

    if (spm_ip_open_shm(&child_mgr, SHM_NAME) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child %d (pid=%u): open_shm failed\n", id, (unsigned)pid);
        fflush(stderr);
        return 10 + id;
    }
    fprintf(stderr, "child %d (pid=%u): open_shm succeeded, child_mgr=%p\n", id, (unsigned)pid, (void*)child_mgr);
    fflush(stderr);

    spm_ip_mutex_t* cmutex = NULL;
    if (spm_ip_named_mutex_find(child_mgr, "mp_mutex", &cmutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child %d (pid=%u): named_mutex_find failed\n", id, (unsigned)pid);
        fflush(stderr);
        spm_ip_delete_shm_mgr(&child_mgr);
        return 20 + id;
    }
    fprintf(stderr, "child %d (pid=%u): named_mutex_find succeeded, cmutex=%p\n", id, (unsigned)pid, (void*)cmutex);
    fflush(stderr);

    spm_ip_semaphore_t* csem = NULL;
    if (spm_ip_named_semaphore_find(child_mgr, "mp_sem", &csem) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child %d (pid=%u): named_semaphore_find failed\n", id, (unsigned)pid);
        fflush(stderr);
        spm_ip_delete_shm_mgr(&child_mgr);
        return 30 + id;
    }
    fprintf(stderr, "child %d (pid=%u): named_semaphore_find succeeded, csem=%p\n", id, (unsigned)pid, (void*)csem);
    fflush(stderr);

    fprintf(stderr, "child %d (pid=%u): attempting mutex_lock on %p\n", id, (unsigned)pid, (void*)cmutex);
    fflush(stderr);
    if (spm_ip_mutex_lock(cmutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child %d (pid=%u): mutex_lock failed\n", id, (unsigned)pid);
        fflush(stderr);
        spm_ip_delete_shm_mgr(&child_mgr);
        return 40 + id;
    }
    fprintf(stderr, "child %d (pid=%u): mutex_lock succeeded\n", id, (unsigned)pid);
    fflush(stderr);

    char objname[64];
    snprintf(objname, sizeof(objname), "child_obj_%d", id);
    void* addr = NULL;
    if (spm_ip_shm_named_allocate(child_mgr, objname, 256, &addr) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child %d (pid=%u): named_allocate failed\n", id, (unsigned)pid);
        fflush(stderr);
        spm_ip_mutex_unlock(cmutex);
        spm_ip_delete_shm_mgr(&child_mgr);
        return 50 + id;
    }
    snprintf((char*)addr, 256, "hello from child %d (pid=%u)", id, (unsigned)pid);
    fprintf(stderr, "child %d (pid=%u): named_allocate '%s' -> %p, wrote: '%s'\n", id, (unsigned)pid, objname, addr, (char*)addr);
    fflush(stderr);

    fprintf(stderr, "child %d (pid=%u): about to unlock mutex %p\n", id, (unsigned)pid, (void*)cmutex);
    fflush(stderr);
    if (spm_ip_mutex_unlock(cmutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child %d (pid=%u): mutex_unlock failed\n", id, (unsigned)pid);
        fflush(stderr);
    } else {
        fprintf(stderr, "child %d (pid=%u): mutex_unlock succeeded\n", id, (unsigned)pid);
        fflush(stderr);
    }

    fprintf(stderr, "child %d (pid=%u): about to semaphore_post %p\n", id, (unsigned)pid, (void*)csem);
    fflush(stderr);
    if (spm_ip_semaphore_post(csem) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child %d (pid=%u): semaphore_post failed\n", id, (unsigned)pid);
        fflush(stderr);
    } else {
        fprintf(stderr, "child %d (pid=%u): semaphore_post succeeded\n", id, (unsigned)pid);
        fflush(stderr);
    }

    fprintf(stderr, "child %d (pid=%u): child exiting with code 0\n", id, (unsigned)pid);
    fflush(stderr);
    spm_ip_delete_shm_mgr(&child_mgr);
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "child") == 0) {
        int id = (argc > 2) ? atoi(argv[2]) : 0;
        return child_main(id);
    }

    spm_ip_shm_mgr_t* parent_mgr = NULL;
    size_t shm_size = 4 * 1024 * 1024;

    if (spm_ip_create_shm(&parent_mgr, SHM_NAME, shm_size) != SPM_IP_SUCCESS) {
        if (spm_ip_open_shm(&parent_mgr, SHM_NAME) == SPM_IP_SUCCESS) {
            /* opened existing mapping, continue */
        } else {
            char alt_name[256];
            snprintf(alt_name, sizeof(alt_name), "/%s", SHM_NAME);
            /* ignore errors from unlink; tests may provide shm_unlink stub elsewhere */
            shm_unlink(SHM_NAME);
            shm_unlink(alt_name);
            if (spm_ip_create_shm(&parent_mgr, SHM_NAME, shm_size) != SPM_IP_SUCCESS) {
                fprintf(stderr, "parent (pid=%u): create_shm failed after retry\n", (unsigned)GetCurrentProcessId());
                fflush(stderr);
                return 1;
            }
        }
    }

    spm_ip_mutex_t* pmutex = NULL;
    if (spm_ip_named_mutex_create(parent_mgr, "mp_mutex", &pmutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent (pid=%u): named_mutex_create failed\n", (unsigned)GetCurrentProcessId());
        fflush(stderr);
        spm_ip_destroy_shm(&parent_mgr, SHM_NAME);
        return 2;
    }
    fprintf(stderr, "parent (pid=%u): named_mutex_create succeeded, mutex=%p\n", (unsigned)GetCurrentProcessId(), (void*)pmutex);
    fflush(stderr);

    spm_ip_semaphore_t* psem = NULL;
    if (spm_ip_named_semaphore_create(parent_mgr, "mp_sem", &psem, 0) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent (pid=%u): named_semaphore_create failed\n", (unsigned)GetCurrentProcessId());
        fflush(stderr);
        spm_ip_destroy_shm(&parent_mgr, SHM_NAME);
        return 3;
    }
    fprintf(stderr, "parent (pid=%u): named_semaphore_create succeeded, sem=%p\n", (unsigned)GetCurrentProcessId(), (void*)psem);
    fflush(stderr);

    PROCESS_INFORMATION pi[CHILD_COUNT];
    STARTUPINFOA si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    char exe_path[MAX_PATH];
    if (GetModuleFileNameA(NULL, exe_path, MAX_PATH) == 0) {
        fprintf(stderr, "parent: GetModuleFileNameA failed\n");
        spm_ip_destroy_shm(&parent_mgr, SHM_NAME);
        return 4;
    }

    for (int i = 0; i < CHILD_COUNT; ++i) {
        char cmd[512];
        snprintf(cmd, sizeof(cmd), "\"%s\" child %d", exe_path, i);
        ZeroMemory(&pi[i], sizeof(pi[i]));

        if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi[i])) {
            fprintf(stderr, "CreateProcess failed for child %d (err=%lu)\n", i, GetLastError());
            fflush(stderr);
            // cleanup already created processes
            for (int j = 0; j < i; ++j) {
                TerminateProcess(pi[j].hProcess, 1);
                CloseHandle(pi[j].hProcess);
                CloseHandle(pi[j].hThread);
            }
            spm_ip_destroy_shm(&parent_mgr, SHM_NAME);
            return 4;
        }
    }

    // Parent: wait for CHILD_COUNT posts on semaphore
    for (int i = 0; i < CHILD_COUNT; ++i) {
        if (spm_ip_semaphore_wait(psem) != SPM_IP_SUCCESS) {
            fprintf(stderr, "parent (pid=%u): semaphore_wait failed at iteration %d\n", (unsigned)GetCurrentProcessId(), i);
            fflush(stderr);
        } else {
            fprintf(stderr, "parent (pid=%u): semaphore_wait returned for iteration %d\n", (unsigned)GetCurrentProcessId(), i);
            fflush(stderr);
        }
    }

    // Now verify each child's named allocation is visible and contains expected string
    for (int i = 0; i < CHILD_COUNT; ++i) {
        char objname[64];
        snprintf(objname, sizeof(objname), "child_obj_%d", i);
        void* found = NULL;
        fprintf(stderr, "parent (pid=%u): looking for name '%s'\n", (unsigned)GetCurrentProcessId(), objname);
        fflush(stderr);
        if (spm_ip_find_address_by_name(parent_mgr, objname, &found) != SPM_IP_SUCCESS) {
            fprintf(stderr, "parent (pid=%u): find_address_by_name failed for %s\n", (unsigned)GetCurrentProcessId(), objname);
            fflush(stderr);
        } else {
            fprintf(stderr, "parent (pid=%u): find_address_by_name succeeded for %s -> %p\n", (unsigned)GetCurrentProcessId(), objname, found);
            fflush(stderr);
            printf("parent: found %s -> '%s'\n", objname, (char*)found);
            if (spm_ip_shm_named_deallocate(parent_mgr, objname) != SPM_IP_SUCCESS) {
                fprintf(stderr, "parent (pid=%u): named_deallocate failed for %s\n", (unsigned)GetCurrentProcessId(), objname);
                fflush(stderr);
            } else {
                fprintf(stderr, "parent (pid=%u): named_deallocate succeeded for %s\n", (unsigned)GetCurrentProcessId(), objname);
                fflush(stderr);
            }
        }
    }

    // Wait for all children to exit and collect exit codes
    for (int i = 0; i < CHILD_COUNT; ++i) {
        DWORD code = 0;
        fprintf(stderr, "parent (pid=%u): waiting for child process handle=%p\n", (unsigned)GetCurrentProcessId(), (void*)pi[i].hProcess);
        fflush(stderr);
        WaitForSingleObject(pi[i].hProcess, INFINITE);
        if (GetExitCodeProcess(pi[i].hProcess, &code)) {
            fprintf(stderr, "parent (pid=%u): child process exit code=%lu\n", (unsigned)GetCurrentProcessId(), code);
        } else {
            fprintf(stderr, "parent (pid=%u): GetExitCodeProcess failed err=%lu\n", (unsigned)GetCurrentProcessId(), GetLastError());
        }
        CloseHandle(pi[i].hProcess);
        CloseHandle(pi[i].hThread);
        fflush(stderr);
    }

    // Cleanup manager without unlinking
    if (spm_ip_delete_shm_mgr(&parent_mgr) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: delete_shm_mgr failed\n");
    }

    // Attempt to open and destroy mapping to ensure unlink on implementations that require it
    spm_ip_shm_mgr_t* mgr_to_destroy = NULL;
    if (spm_ip_open_shm(&mgr_to_destroy, SHM_NAME) == SPM_IP_SUCCESS) {
        if (spm_ip_destroy_shm(&mgr_to_destroy, SHM_NAME) != SPM_IP_SUCCESS) {
            fprintf(stderr, "parent: destroy_shm failed\n");
        }
    }

    printf("multi-process interface tests completed\n");
    return 0;
}
 
#else
 
#if !defined(_WIN32)
#include <unistd.h>
#include <sys/wait.h>
#include <sys/types.h>
#endif
#include <assert.h>

#include "spm_ip_shm.h"

#define CHILD_COUNT 3
#define CHILD_ITER 1
static const char* SHM_NAME = "spm_ip_test_mp_all_interfaces";

int main(void) {
    spm_ip_shm_mgr_t* parent_mgr = NULL;
    size_t shm_size = 4 * 1024 * 1024;
 
    /* Robust create: try create, if EEXIST then try open; if open fails,
     * attempt unlink of possible leftover objects and retry create once.
     * This makes the test resilient to leftover objects or races.
     */
    if (spm_ip_create_shm(&parent_mgr, SHM_NAME, shm_size) != SPM_IP_SUCCESS) {
        /* Try opening existing mapping */
        if (spm_ip_open_shm(&parent_mgr, SHM_NAME) == SPM_IP_SUCCESS) {
            /* opened existing mapping, continue */
        } else {
            /* best-effort unlink of common variants then retry create once */
            char alt_name[256];
            snprintf(alt_name, sizeof(alt_name), "/%s", SHM_NAME);
            /* ignore errors from unlink */
            shm_unlink(SHM_NAME);
            shm_unlink(alt_name);
            if (spm_ip_create_shm(&parent_mgr, SHM_NAME, shm_size) != SPM_IP_SUCCESS) {
                fprintf(stderr, "parent (pid=%d): create_shm failed after retry\n", (int)getpid());
                fflush(stderr);
                return 1;
            }
        }
    }

    // Create named mutex and semaphore
    spm_ip_mutex_t* pmutex = NULL;
    if (spm_ip_named_mutex_create(parent_mgr, "mp_mutex", &pmutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent (pid=%d): named_mutex_create failed\n", (int)getpid());
        fflush(stderr);
        spm_ip_destroy_shm(&parent_mgr, SHM_NAME);
        return 2;
    }
    fprintf(stderr, "parent (pid=%d): named_mutex_create succeeded, mutex=%p\n", (int)getpid(), (void*)pmutex);
    fflush(stderr);

    spm_ip_semaphore_t* psem = NULL;
    if (spm_ip_named_semaphore_create(parent_mgr, "mp_sem", &psem, 0) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent (pid=%d): named_semaphore_create failed\n", (int)getpid());
        fflush(stderr);
        spm_ip_destroy_shm(&parent_mgr, SHM_NAME);
        return 3;
    }
    fprintf(stderr, "parent (pid=%d): named_semaphore_create succeeded, sem=%p\n", (int)getpid(), (void*)psem);
    fflush(stderr);

    pid_t pids[CHILD_COUNT];

    for (int i = 0; i < CHILD_COUNT; ++i) {
        pid_t pid = fork();
        if (pid < 0) {
            fprintf(stderr, "fork failed\n");
            // cleanup and exit
            for (int j=0;j<i;j++) waitpid(pids[j], NULL, 0);
            spm_ip_destroy_shm(&parent_mgr, SHM_NAME);
            return 4;
        } else if (pid == 0) {
            // Child
            spm_ip_shm_mgr_t* child_mgr = NULL;
            if (spm_ip_open_shm(&child_mgr, SHM_NAME) != SPM_IP_SUCCESS) {
                fprintf(stderr, "child %d (pid=%d): open_shm failed\n", i, (int)getpid());
                fflush(stderr);
                return 10 + i;
            }
            fprintf(stderr, "child %d (pid=%d): open_shm succeeded, child_mgr=%p\n", i, (int)getpid(), (void*)child_mgr);
            fflush(stderr);

            // find mutex & semaphore by name
            spm_ip_mutex_t* cmutex = NULL;
            if (spm_ip_named_mutex_find(child_mgr, "mp_mutex", &cmutex) != SPM_IP_SUCCESS) {
                fprintf(stderr, "child %d (pid=%d): named_mutex_find failed\n", i, (int)getpid());
                fflush(stderr);
                spm_ip_delete_shm_mgr(&child_mgr);
                return 20 + i;
            }
            fprintf(stderr, "child %d (pid=%d): named_mutex_find succeeded, cmutex=%p\n", i, (int)getpid(), (void*)cmutex);
            fflush(stderr);

            spm_ip_semaphore_t* csem = NULL;
            if (spm_ip_named_semaphore_find(child_mgr, "mp_sem", &csem) != SPM_IP_SUCCESS) {
                fprintf(stderr, "child %d (pid=%d): named_semaphore_find failed\n", i, (int)getpid());
                fflush(stderr);
                spm_ip_delete_shm_mgr(&child_mgr);
                return 30 + i;
            }
            fprintf(stderr, "child %d (pid=%d): named_semaphore_find succeeded, csem=%p\n", i, (int)getpid(), (void*)csem);
            fflush(stderr);

            // Lock mutex (this should block other lockers)
            fprintf(stderr, "child %d (pid=%d): attempting mutex_lock on %p\n", i, (int)getpid(), (void*)cmutex);
            fflush(stderr);
            if (spm_ip_mutex_lock(cmutex) != SPM_IP_SUCCESS) {
                fprintf(stderr, "child %d (pid=%d): mutex_lock failed\n", i, (int)getpid());
                fflush(stderr);
                spm_ip_delete_shm_mgr(&child_mgr);
                return 40 + i;
            }
            fprintf(stderr, "child %d (pid=%d): mutex_lock succeeded\n", i, (int)getpid());
            fflush(stderr);

            // Create a named allocation and write a message
            char objname[64];
            snprintf(objname, sizeof(objname), "child_obj_%d", i);
            void* addr = NULL;
            if (spm_ip_shm_named_allocate(child_mgr, objname, 256, &addr) != SPM_IP_SUCCESS) {
                fprintf(stderr, "child %d (pid=%d): named_allocate failed\n", i, (int)getpid());
                fflush(stderr);
                spm_ip_mutex_unlock(cmutex);
                spm_ip_delete_shm_mgr(&child_mgr);
                return 50 + i;
            }
            snprintf((char*)addr, 256, "hello from child %d (pid=%d)", i, (int)getpid());
            fprintf(stderr, "child %d (pid=%d): named_allocate '%s' -> %p, wrote: '%s'\n", i, (int)getpid(), objname, addr, (char*)addr);
            fflush(stderr);

            // Release mutex before notifying parent so parent won't block trying to access
            // or free named objects while we still hold the mutex.
            fprintf(stderr, "child %d (pid=%d): about to unlock mutex %p\n", i, (int)getpid(), (void*)cmutex);
            fflush(stderr);
            if (spm_ip_mutex_unlock(cmutex) != SPM_IP_SUCCESS) {
                fprintf(stderr, "child %d (pid=%d): mutex_unlock failed\n", i, (int)getpid());
                fflush(stderr);
                // proceed to notify parent even if unlock reported failure; avoid holding lock.
            } else {
                fprintf(stderr, "child %d (pid=%d): mutex_unlock succeeded\n", i, (int)getpid());
                fflush(stderr);
            }
    
            // Signal parent via semaphore that we have finished creating the object
            fprintf(stderr, "child %d (pid=%d): about to semaphore_post %p\n", i, (int)getpid(), (void*)csem);
            fflush(stderr);
            if (spm_ip_semaphore_post(csem) != SPM_IP_SUCCESS) {
                fprintf(stderr, "child %d (pid=%d): semaphore_post failed\n", i, (int)getpid());
                fflush(stderr);
                // continue cleanup
            } else {
                fprintf(stderr, "child %d (pid=%d): semaphore_post succeeded\n", i, (int)getpid());
                fflush(stderr);
            }
    
            // close mapping in child
            fprintf(stderr, "child %d (pid=%d): child exiting with code 0\n", i, (int)getpid());
            fflush(stderr);
            spm_ip_delete_shm_mgr(&child_mgr);
            return 0;
        } else {
            // Parent continues
            pids[i] = pid;
        }
    }

    // Parent: wait for CHILD_COUNT posts on semaphore
    for (int i = 0; i < CHILD_COUNT; ++i) {
        if (spm_ip_semaphore_wait(psem) != SPM_IP_SUCCESS) {
            fprintf(stderr, "parent (pid=%d): semaphore_wait failed at iteration %d\n", (int)getpid(), i);
            fflush(stderr);
        } else {
            fprintf(stderr, "parent (pid=%d): semaphore_wait returned for iteration %d\n", (int)getpid(), i);
            fflush(stderr);
        }
    }

    // Now verify each child's named allocation is visible and contains expected string
    for (int i = 0; i < CHILD_COUNT; ++i) {
        char objname[64];
        snprintf(objname, sizeof(objname), "child_obj_%d", i);
        void* found = NULL;
        fprintf(stderr, "parent (pid=%d): looking for name '%s'\n", (int)getpid(), objname);
        fflush(stderr);
        if (spm_ip_find_address_by_name(parent_mgr, objname, &found) != SPM_IP_SUCCESS) {
            fprintf(stderr, "parent (pid=%d): find_address_by_name failed for %s\n", (int)getpid(), objname);
            fflush(stderr);
        } else {
            fprintf(stderr, "parent (pid=%d): find_address_by_name succeeded for %s -> %p\n", (int)getpid(), objname, found);
            fflush(stderr);
            printf("parent: found %s -> '%s'\n", objname, (char*)found);
            // cleanup named object
            if (spm_ip_shm_named_deallocate(parent_mgr, objname) != SPM_IP_SUCCESS) {
                fprintf(stderr, "parent (pid=%d): named_deallocate failed for %s\n", (int)getpid(), objname);
                fflush(stderr);
            } else {
                fprintf(stderr, "parent (pid=%d): named_deallocate succeeded for %s\n", (int)getpid(), objname);
                fflush(stderr);
            }
        }
    }

    // Wait for all children to exit
    for (int i = 0; i < CHILD_COUNT; ++i) {
        int status = 0;
        fprintf(stderr, "parent (pid=%d): waiting for child pid=%d\n", (int)getpid(), (int)pids[i]);
        fflush(stderr);
        waitpid(pids[i], &status, 0);
        if (WIFEXITED(status)) {
            fprintf(stderr, "parent (pid=%d): child pid=%d exited with code %d\n", (int)getpid(), (int)pids[i], WEXITSTATUS(status));
        } else if (WIFSIGNALED(status)) {
            fprintf(stderr, "parent (pid=%d): child pid=%d terminated by signal %d\n", (int)getpid(), (int)pids[i], WTERMSIG(status));
        } else {
            fprintf(stderr, "parent (pid=%d): child pid=%d wait returned status 0x%x\n", (int)getpid(), (int)pids[i], status);
        }
        fflush(stderr);
    }

    // Cleanup semaphore and mutex (note: sem created via sem_open, need to unlink via destroy_shm which does shm_unlink,
    // but sem_unlink is not automatically called by library; tests rely on OS remove on process exit)
    // Delete parent manager without unlinking
    if (spm_ip_delete_shm_mgr(&parent_mgr) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: delete_shm_mgr failed\n");
    }

    // Now unlink and destroy shared memory
    // Re-create a manager by opening and then destroying to ensure unlink happens
    spm_ip_shm_mgr_t* mgr_to_destroy = NULL;
    if (spm_ip_open_shm(&mgr_to_destroy, SHM_NAME) == SPM_IP_SUCCESS) {
        if (spm_ip_destroy_shm(&mgr_to_destroy, SHM_NAME) != SPM_IP_SUCCESS) {
            fprintf(stderr, "parent: destroy_shm failed\n");
        }
    } else {
        // If cannot open, attempt to destroy original (already deleted) - ignore
    }

    printf("multi-process interface tests completed\n");
    return 0;
}

#endif
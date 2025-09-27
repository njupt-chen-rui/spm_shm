/*
 * tests/test_all_interfaces_mp.c
 *
 * Cross-platform multi-process tests for spm_ip_shm API.
 *
 * Unified single-main implementation: parent creates shared memory and named sync
 * objects, then spawns children. On Windows children are spawned via CreateProcess
 * with the same executable (argv[1]=="child" mode). On POSIX fork is used.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <assert.h>

#ifdef _WIN32
#include <windows.h>
#include <process.h>
#else
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#endif

#include "spm_ip_shm.h"

#ifndef CHILD_COUNT
#define CHILD_COUNT 3
#endif
#ifndef CHILD_ITER
#define CHILD_ITER 1
#endif

static const char* SHM_NAME = "spm_ip_test_mp_all_interfaces";

static int child_entry(spm_ip_shm_mgr_t* mgr, int id) {
    spm_ip_mutex_t* cmutex = NULL;
    if (spm_ip_named_mutex_find(mgr, "mp_mutex", &cmutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child %d: named_mutex_find failed\n", id);
        return 20 + id;
    }

    spm_ip_semaphore_t* csem = NULL;
    if (spm_ip_named_semaphore_find(mgr, "mp_sem", &csem) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child %d: named_semaphore_find failed\n", id);
        return 30 + id;
    }

    if (spm_ip_mutex_lock(cmutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child %d: mutex_lock failed\n", id);
        return 40 + id;
    }

    char objname[64];
    snprintf(objname, sizeof(objname), "child_obj_%d", id);
    void* addr = NULL;
    if (spm_ip_shm_named_allocate(mgr, objname, 256, &addr) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child %d: named_allocate failed\n", id);
        spm_ip_mutex_unlock(cmutex);
        return 50 + id;
    }
    snprintf((char*)addr, 256, "hello from child %d", id);

    spm_ip_mutex_unlock(cmutex);

    if (spm_ip_semaphore_post(csem) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child %d: semaphore_post failed\n", id);
        return 60 + id;
    }

    return 0;
}

static int run_child_mode(int argc, char** argv) {
    int id = (argc > 2) ? atoi(argv[2]) : 0;
    spm_ip_shm_mgr_t* mgr = NULL;
    if (spm_ip_open_shm(&mgr, SHM_NAME) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child %d: open_shm failed\n", id);
        return 10 + id;
    }
    int r = child_entry(mgr, id);
    spm_ip_delete_shm_mgr(&mgr);
    return r;
}

int main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "child") == 0) {
        return run_child_mode(argc, argv);
    }

    spm_ip_shm_mgr_t* parent_mgr = NULL;
    size_t shm_size = 4 * 1024 * 1024;

    if (spm_ip_create_shm(&parent_mgr, SHM_NAME, shm_size) != SPM_IP_SUCCESS) {
#ifdef _WIN32
        if (spm_ip_open_shm(&parent_mgr, SHM_NAME) != SPM_IP_SUCCESS) {
            fprintf(stderr, "parent: spm_ip_create_shm/open_shm failed\n");
            return 1;
        }
#else
        if (spm_ip_open_shm(&parent_mgr, SHM_NAME) == SPM_IP_SUCCESS) {
            /* opened existing mapping */
        } else {
            char alt_name[256];
            snprintf(alt_name, sizeof(alt_name), "/%s", SHM_NAME);
            /* best-effort unlink on POSIX variants */
            shm_unlink(SHM_NAME);
            shm_unlink(alt_name);
            if (spm_ip_create_shm(&parent_mgr, SHM_NAME, shm_size) != SPM_IP_SUCCESS) {
                fprintf(stderr, "parent: create_shm failed after retry\n");
                return 1;
            }
        }
#endif
    }

    spm_ip_mutex_t* pmutex = NULL;
    if (spm_ip_named_mutex_create(parent_mgr, "mp_mutex", &pmutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: named_mutex_create failed\n");
        spm_ip_destroy_shm(&parent_mgr, SHM_NAME);
        return 2;
    }

    spm_ip_semaphore_t* psem = NULL;
    if (spm_ip_named_semaphore_create(parent_mgr, "mp_sem", &psem, 0) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: named_semaphore_create failed\n");
        spm_ip_destroy_shm(&parent_mgr, SHM_NAME);
        return 3;
    }

#ifdef _WIN32
    // Spawn children via CreateProcess
    STARTUPINFOA si;
    PROCESS_INFORMATION pi[CHILD_COUNT];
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
            for (int j = 0; j < i; ++j) {
                TerminateProcess(pi[j].hProcess, 1);
                CloseHandle(pi[j].hProcess); CloseHandle(pi[j].hThread);
            }
            spm_ip_destroy_shm(&parent_mgr, SHM_NAME);
            return 4;
        }
    }
#else
    pid_t pids[CHILD_COUNT];
    for (int i = 0; i < CHILD_COUNT; ++i) {
        pid_t pid = fork();
        if (pid < 0) {
            fprintf(stderr, "fork failed\n");
            for (int j = 0; j < i; ++j) waitpid(pids[j], NULL, 0);
            spm_ip_destroy_shm(&parent_mgr, SHM_NAME);
            return 4;
        } else if (pid == 0) {
            spm_ip_shm_mgr_t* child_mgr = NULL;
            if (spm_ip_open_shm(&child_mgr, SHM_NAME) != SPM_IP_SUCCESS) {
                fprintf(stderr, "child %d: open_shm failed\n", i);
                _exit(10 + i);
            }
            int r = child_entry(child_mgr, i);
            spm_ip_delete_shm_mgr(&child_mgr);
            _exit(r);
        } else {
            pids[i] = pid;
        }
    }
#endif

    // Parent waits on semaphore posts from children
    for (int i = 0; i < CHILD_COUNT; ++i) {
        if (spm_ip_semaphore_wait(psem) != SPM_IP_SUCCESS) {
            fprintf(stderr, "parent: semaphore_wait failed at iteration %d\n", i);
        }
    }

    // Verify named allocations and cleanup
    for (int i = 0; i < CHILD_COUNT; ++i) {
        char objname[64];
        snprintf(objname, sizeof(objname), "child_obj_%d", i);
        void* found = NULL;
        if (spm_ip_find_address_by_name(parent_mgr, objname, &found) == SPM_IP_SUCCESS && found) {
            printf("parent: found %s -> '%s'\n", objname, (char*)found);
            spm_ip_shm_named_deallocate(parent_mgr, objname);
        } else {
            fprintf(stderr, "parent: missing named object %s\n", objname);
        }
    }

    // Wait for child processes to exit and collect status
#ifdef _WIN32
    for (int i = 0; i < CHILD_COUNT; ++i) {
        DWORD code = 0;
        WaitForSingleObject(pi[i].hProcess, INFINITE);
        if (GetExitCodeProcess(pi[i].hProcess, &code)) {
            fprintf(stderr, "parent: child process exit code=%lu\n", code);
        }
        CloseHandle(pi[i].hProcess); CloseHandle(pi[i].hThread);
    }
#else
    for (int i = 0; i < CHILD_COUNT; ++i) {
        int status = 0;
        waitpid(pids[i], &status, 0);
    }
#endif

    // Cleanup managers and destroy shared memory
    spm_ip_delete_shm_mgr(&parent_mgr);
    spm_ip_shm_mgr_t* mgr_to_destroy = NULL;
    if (spm_ip_open_shm(&mgr_to_destroy, SHM_NAME) == SPM_IP_SUCCESS) {
        spm_ip_destroy_shm(&mgr_to_destroy, SHM_NAME);
    }

    printf("multi-process interface tests completed\n");
    return 0;
}

/*
 * tests/test_semaphore_crossproc.c
 *
 * Cross-process semaphore tests for spm_ip_shm API.
 *
 * Tests:
 *  - release_children: semaphore init 0, children wait, parent posts N times to release
 *  - try_wait_share: semaphore init K, spawn M children, K should succeed try_wait
 *
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef _WIN32
#include <windows.h>
#include <process.h>
#include <assert.h>
#else
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <assert.h>
#endif

#include "spm_ip_shm.h"

#define RELEASE_CHILD_COUNT 4
#define TRY_WAIT_CHILD_COUNT 6

static const char* SHM_NAME = "spm_ip_test_semaphore_crossproc";
static const char* SEM_RELEASE_NAME = "sem_release_children";
static const char* SEM_TRY_NAME = "sem_try_test";
static const char* CHILD_MSG_PREFIX = "sem_child_msg_";

/* Child role: release-waiter: wait on semaphore then write a named allocation */
static int child_release_waiter(int id) {
    spm_ip_shm_mgr_t* mgr = NULL;
    if (spm_ip_open_shm(&mgr, SHM_NAME) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child_release %d: open_shm failed\n", id);
        return 1;
    }
    spm_ip_semaphore_t* sem = NULL;
    if (spm_ip_named_semaphore_find(mgr, SEM_RELEASE_NAME, &sem) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child_release %d: named_semaphore_find failed\n", id);
        spm_ip_delete_shm_mgr(&mgr);
        return 2;
    }
    if (spm_ip_semaphore_wait(sem) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child_release %d: semaphore_wait failed\n", id);
        spm_ip_delete_shm_mgr(&mgr);
        return 3;
    }
    /* create named allocation to signal completion and write pid */
    char objname[64];
    snprintf(objname, sizeof(objname), "%s%d", CHILD_MSG_PREFIX, id);
    void* addr = NULL;
    if (spm_ip_shm_named_allocate(mgr, objname, 128, &addr) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child_release %d: named_allocate failed\n", id);
        spm_ip_delete_shm_mgr(&mgr);
        return 4;
    }
#ifdef _WIN32
    snprintf((char*)addr, 128, "released id=%d pid=%lu", id, (unsigned long)GetCurrentProcessId());
#else
    snprintf((char*)addr, 128, "released id=%d pid=%d", id, (int)getpid());
#endif
    spm_ip_delete_shm_mgr(&mgr);
    return 0;
}

/* Child role: try-wait: attempt try_wait and create named result indicating success/fail */
static int child_try_wait(int id) {
    spm_ip_shm_mgr_t* mgr = NULL;
    if (spm_ip_open_shm(&mgr, SHM_NAME) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child_try %d: open_shm failed\n", id);
        return 1;
    }
    spm_ip_semaphore_t* sem = NULL;
    if (spm_ip_named_semaphore_find(mgr, SEM_TRY_NAME, &sem) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child_try %d: named_semaphore_find failed\n", id);
        spm_ip_delete_shm_mgr(&mgr);
        return 2;
    }
    bool success = false;
    if (spm_ip_semaphore_try_wait(sem, &success) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child_try %d: semaphore_try_wait failed\n", id);
        spm_ip_delete_shm_mgr(&mgr);
        return 3;
    }
    char objname[64];
    snprintf(objname, sizeof(objname), "%stry_%d", CHILD_MSG_PREFIX, id);
    void* addr = NULL;
    if (spm_ip_shm_named_allocate(mgr, objname, 64, &addr) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child_try %d: named_alloc failed\n", id);
        spm_ip_delete_shm_mgr(&mgr);
        return 4;
    }
#ifdef _WIN32
    snprintf((char*)addr, 64, "try_result id=%d success=%d pid=%lu", id, success ? 1 : 0, (unsigned long)GetCurrentProcessId());
#else
    snprintf((char*)addr, 64, "try_result id=%d success=%d pid=%d", id, success ? 1 : 0, (int)getpid());
#endif
    spm_ip_delete_shm_mgr(&mgr);
    return success ? 0 : 10;
}

int main(int argc, char** argv) {
    /* Child mode detection (used by Windows and when parent execs child on POSIX) */
    if (argc > 1 && strcmp(argv[1], "child_release") == 0) {
        int id = (argc > 2) ? atoi(argv[2]) : 0;
        return child_release_waiter(id);
    }
    if (argc > 1 && strcmp(argv[1], "child_try") == 0) {
        int id = (argc > 2) ? atoi(argv[2]) : 0;
        return child_try_wait(id);
    }

    /* Parent: prepare shared memory and semaphores */
    spm_ip_shm_mgr_t* mgr = NULL;
    size_t shm_size = 2 * 1024 * 1024;
    if (spm_ip_create_shm(&mgr, SHM_NAME, shm_size) != SPM_IP_SUCCESS) {
        /* attempt open existing mapping */
        if (spm_ip_open_shm(&mgr, SHM_NAME) != SPM_IP_SUCCESS) {
            fprintf(stderr, "parent: create/open shm failed\n");
            return 1;
        }
    }

    /* Test A: release_children */
    spm_ip_semaphore_t* sem_release = NULL;
    if (spm_ip_named_semaphore_create(mgr, SEM_RELEASE_NAME, &sem_release, 0) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: create release semaphore failed\n");
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 2;
    }

#ifdef _WIN32
    /* Spawn child processes using CreateProcess */
    PROCESS_INFORMATION pinfo[RELEASE_CHILD_COUNT];
    STARTUPINFOA si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    char exe_path[MAX_PATH];
    if (GetModuleFileNameA(NULL, exe_path, MAX_PATH) == 0) {
        fprintf(stderr, "parent: GetModuleFileNameA failed\n");
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 3;
    }
    for (int i = 0; i < RELEASE_CHILD_COUNT; ++i) {
        char cmd[512];
        snprintf(cmd, sizeof(cmd), "\"%s\" child_release %d", exe_path, i);
        ZeroMemory(&pinfo[i], sizeof(pinfo[i]));
        if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pinfo[i])) {
            fprintf(stderr, "parent: CreateProcess failed for child %d (err=%lu)\n", i, GetLastError());
            for (int j=0;j<i;j++) {
                TerminateProcess(pinfo[j].hProcess, 1);
                CloseHandle(pinfo[j].hProcess); CloseHandle(pinfo[j].hThread);
            }
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 4;
        }
    }
    /* Give children time to block on semaphore */
    Sleep(1000);

    /* Post semaphore RELEASE_CHILD_COUNT times to release children */
    for (int i = 0; i < RELEASE_CHILD_COUNT; ++i) {
        if (spm_ip_semaphore_post(sem_release) != SPM_IP_SUCCESS) {
            fprintf(stderr, "parent: semaphore_post failed at %d\n", i);
        }
    }

    /* wait for children and verify named allocations */
    for (int i = 0; i < RELEASE_CHILD_COUNT; ++i) {
        WaitForSingleObject(pinfo[i].hProcess, INFINITE);
        CloseHandle(pinfo[i].hProcess); CloseHandle(pinfo[i].hThread);
    }

#else
    pid_t pids[RELEASE_CHILD_COUNT];
    for (int i = 0; i < RELEASE_CHILD_COUNT; ++i) {
        pid_t pid = fork();
        if (pid < 0) {
            fprintf(stderr, "fork failed\n");
            for (int j=0;j<i;j++) waitpid(pids[j], NULL, 0);
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 3;
        } else if (pid == 0) {
            char arg0[32]; snprintf(arg0, sizeof(arg0), "%d", i);
            execlp(argv[0], argv[0], "child_release", arg0, (char*)NULL);
            _exit(255);
        } else {
            pids[i] = pid;
        }
    }
    /* give children time to block on semaphore */
    sleep(1);
    /* Post semaphore RELEASE_CHILD_COUNT times to release children */
    for (int i = 0; i < RELEASE_CHILD_COUNT; ++i) {
        if (spm_ip_semaphore_post(sem_release) != SPM_IP_SUCCESS) {
            fprintf(stderr, "parent: semaphore_post failed at %d\n", i);
        }
    }
    /* wait for children and verify named allocations */
    for (int i = 0; i < RELEASE_CHILD_COUNT; ++i) {
        int status = 0;
        waitpid(pids[i], &status, 0);
    }
#endif

    for (int i = 0; i < RELEASE_CHILD_COUNT; ++i) {
        char objname[64];
        snprintf(objname, sizeof(objname), "%s%d", CHILD_MSG_PREFIX, i);
        void* found = NULL;
        if (spm_ip_find_address_by_name(mgr, objname, &found) == SPM_IP_SUCCESS && found) {
            printf("parent: found %s -> '%s'\n", objname, (char*)found);
            spm_ip_shm_named_deallocate(mgr, objname);
        } else {
            fprintf(stderr, "parent: missing named object %s\n", objname);
        }
    }

    /* Test B: try_wait behavior */
    spm_ip_semaphore_t* sem_try = NULL;
    int initial = 2; /* only two children should succeed try_wait */
    if (spm_ip_named_semaphore_create(mgr, SEM_TRY_NAME, &sem_try, initial) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: create try semaphore failed\n");
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 4;
    }

#ifdef _WIN32
    /* spawn child_try processes */
    PROCESS_INFORMATION pinfo2[TRY_WAIT_CHILD_COUNT];
    ZeroMemory(&si, sizeof(si));
    for (int i = 0; i < TRY_WAIT_CHILD_COUNT; ++i) {
        char cmd[512];
        snprintf(cmd, sizeof(cmd), "\"%s\" child_try %d", exe_path, i);
        ZeroMemory(&pinfo2[i], sizeof(pinfo2[i]));
        if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pinfo2[i])) {
            fprintf(stderr, "parent: CreateProcess failed for child_try %d (err=%lu)\n", i, GetLastError());
            for (int j=0;j<i;j++) {
                TerminateProcess(pinfo2[j].hProcess, 1);
                CloseHandle(pinfo2[j].hProcess); CloseHandle(pinfo2[j].hThread);
            }
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 5;
        }
    }
    /* wait for children */
    for (int i = 0; i < TRY_WAIT_CHILD_COUNT; ++i) {
        WaitForSingleObject(pinfo2[i].hProcess, INFINITE);
        CloseHandle(pinfo2[i].hProcess); CloseHandle(pinfo2[i].hThread);
    }
#else
    pid_t p2[TRY_WAIT_CHILD_COUNT];
    for (int i = 0; i < TRY_WAIT_CHILD_COUNT; ++i) {
        pid_t pid = fork();
        if (pid < 0) {
            fprintf(stderr, "fork failed\n");
            for (int j=0;j<i;j++) waitpid(p2[j], NULL, 0);
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 5;
        } else if (pid == 0) {
            char arg0[32]; snprintf(arg0, sizeof(arg0), "%d", i);
            execlp(argv[0], argv[0], "child_try", arg0, (char*)NULL);
            _exit(254);
        } else {
            p2[i] = pid;
        }
    }
    /* wait for children */
    for (int i = 0; i < TRY_WAIT_CHILD_COUNT; ++i) {
        int status = 0;
        waitpid(p2[i], &status, 0);
    }
#endif

    /* count successes */
    int success_count = 0;
    for (int i = 0; i < TRY_WAIT_CHILD_COUNT; ++i) {
        char objname[64];
        snprintf(objname, sizeof(objname), "%stry_%d", CHILD_MSG_PREFIX, i);
        void* found = NULL;
        if (spm_ip_find_address_by_name(mgr, objname, &found) == SPM_IP_SUCCESS && found) {
            printf("parent: try result %s -> '%s'\n", objname, (char*)found);
            if (strstr((char*)found, "success=1") != NULL) success_count++;
            spm_ip_shm_named_deallocate(mgr, objname);
        } else {
            fprintf(stderr, "parent: missing try result %s\n", objname);
        }
    }
    printf("parent: try_wait success_count=%d expected=%d\n", success_count, initial);

    /* cleanup */
    if (spm_ip_destroy_shm(&mgr, SHM_NAME) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: destroy_shm failed\n");
        return 6;
    }

    printf("semaphore cross-process tests completed\n");
    return 0;
}
/*
 * tests/test_spm_ip_concurrent.c
 *
 * Multi-process stress test for spm_ip_shm named allocation and lookup.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "spm_ip_shm.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#include <sys/types.h>
#endif

#define CHILD_ITERATIONS 20
#define CHILD_COUNT 4
static spm_ip_shm_mgr_t* g_mgr = NULL;

static int child_main(const char* shm_name, int iterations, int id) {
    /* Try to reuse inherited mapping (g_mgr) when forked; otherwise open by name. */
    spm_ip_shm_mgr_t* mgr = g_mgr;
    if (!mgr) {
        if (spm_ip_open_shm(&mgr, shm_name) != SPM_IP_SUCCESS) {
            fprintf(stderr, "child %d: open_shm failed\n", id);
            return 1;
        }
    }
    char objname[64];
    for (int i=0;i<iterations;i++) {
        snprintf(objname, sizeof(objname), "worker_%d_%d", id, i);
        void* addr = NULL;
        if (spm_ip_shm_named_allocate(mgr, objname, 256, &addr) == SPM_IP_SUCCESS && addr) {
            /* write a small pattern */
            snprintf((char*)addr, 256, "pid=%d iter=%d", id, i);
            /* debug: report progress periodically to stderr */
            if ((i % 5) == 0) {
                fprintf(stderr, "child %d: iter=%d\n", id, i);
            }
            void* found = NULL;
            if (spm_ip_find_address_by_name(mgr, objname, &found) != SPM_IP_SUCCESS) {
                fprintf(stderr,"child %d: find failed for %s\n", id, objname);
            }
            if (spm_ip_shm_named_deallocate(mgr, objname) != SPM_IP_SUCCESS) {
                fprintf(stderr,"child %d: dealloc failed for %s\n", id, objname);
            }
        } else {
            /* allocation failed, retry briefly */
#ifdef _WIN32
            Sleep(1);
#else
            usleep(1000);
#endif
        }
    }
    /* Unmap/free manager in child process (safe: affects only this process). */
    spm_ip_delete_shm_mgr(&mgr);
    return 0;
}

int main(int argc, char** argv) {
// #ifdef _WIN32
    const char* shm_name = "spm_ip_test_concurrent";
// #else
    // const char* shm_name = "/spm_ip_test_concurrent";
// #endif
    if (argc>1 && strcmp(argv[1],"child")==0) {
        int iterations = (argc>3)?atoi(argv[3]):CHILD_ITERATIONS;
        int id = (argc>4)?atoi(argv[4]):0;
        return child_main(shm_name, iterations, id);
    }

    /* Parent: create shm and spawn children */
    size_t shm_size = 8 * 1024 * 1024;
    if (spm_ip_create_shm(&g_mgr, shm_name, shm_size) != SPM_IP_SUCCESS) {
        fprintf(stderr,"parent: create_shm failed\n");
        return 2;
    }

#ifdef _WIN32
    /* spawn child processes (robust CreateProcess argv handling) */
    char exe_path[MAX_PATH];
    DWORD len = GetModuleFileNameA(NULL, exe_path, MAX_PATH);
    if (len == 0) {
        fprintf(stderr, "parent: GetModuleFileName failed\n");
        spm_ip_destroy_shm(&g_mgr, shm_name);
        return 3;
    }
    PROCESS_INFORMATION pi[CHILD_COUNT];
    for (int i = 0; i < CHILD_COUNT; ++i) {
        char cmd[1024];
        /* Primary form: full command line with quoted exe path */
        snprintf(cmd, sizeof(cmd), "\"%s\" child %s %d %d", exe_path, shm_name, CHILD_ITERATIONS, i);
        STARTUPINFOA si;
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        ZeroMemory(&pi[i], sizeof(pi[i]));

        BOOL created = CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi[i]);
        if (!created) {
            /* Fallback: provide exe as application name and a separate command line */
            char cmd2[512];
            snprintf(cmd2, sizeof(cmd2), "child %s %d %d", shm_name, CHILD_ITERATIONS, i);
            created = CreateProcessA(exe_path, cmd2, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi[i]);
        }
        if (!created) {
            fprintf(stderr, "parent: CreateProcess failed for child %d (err=%lu)\n", i, GetLastError());
            /* terminate any already-started children */
            for (int j = 0; j < i; ++j) {
                TerminateProcess(pi[j].hProcess, 1);
                CloseHandle(pi[j].hProcess);
                CloseHandle(pi[j].hThread);
            }
            spm_ip_destroy_shm(&g_mgr, shm_name);
            return 4;
        }
    }

    /* wait for children */
    for (int i = 0; i < CHILD_COUNT; ++i) {
        WaitForSingleObject(pi[i].hProcess, INFINITE);
        CloseHandle(pi[i].hProcess);
        CloseHandle(pi[i].hThread);
    }
#else
    pid_t pids[CHILD_COUNT];
    for (int i=0;i<CHILD_COUNT;i++) {
        pid_t pid = fork();
        if (pid==0) {
            /* child */
            int r = child_main(shm_name, CHILD_ITERATIONS, i);
            return r;
        } else if (pid>0) {
            pids[i]=pid;
        } else {
            fprintf(stderr,"fork failed\n"); return 5;
        }
    }
    /* wait */
    for (int i=0;i<CHILD_COUNT;i++) {
        int status=0; waitpid(pids[i], &status, 0);
    }
#endif

    /* cleanup */
    if (spm_ip_destroy_shm(&g_mgr, shm_name) != SPM_IP_SUCCESS) {
        fprintf(stderr,"parent: destroy_shm failed\n");
        return 6;
    }
    printf("concurrent test completed\n");
    return 0;
}
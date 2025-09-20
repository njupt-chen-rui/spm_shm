#include "spm_ip_shm.h"
#include "spm_xp_shm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#if defined(_WIN32) || defined(_WIN64)
#include <windows.h>
#include <process.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#endif

/* example: demonstrates inter-process named mutex behavior.
   Build and run on POSIX:
     gcc -o spm_ip_mutex_example examples/spm_ip_mutex_example.c -lpthread
     ./spm_ip_mutex_example
   On Windows the example will spawn a child process automatically.
*/

static const char* SHM_NAME = "example_mutex_shm";
static const char* MUTEX_NAME = "example_inter_mutex";

int run_child(void) {
    spm_ip_shm_mgr_t* mgr = NULL;
    if (spm_ip_open_shm(&mgr, SHM_NAME) != SPM_IP_SUCCESS || !mgr) {
        printf("child: failed to open shm\n");
        return 2;
    }

    spm_ip_mutex_t* mutex = NULL;
    if (spm_ip_named_mutex_find(mgr, MUTEX_NAME, &mutex) != SPM_IP_SUCCESS || !mutex) {
        printf("child: failed to find mutex\n");
        spm_ip_delete_shm_mgr(&mgr);
        return 3;
    }

    /* Try non-blocking using underlying xp trylock */
    if (spm_xp_mutex_trylock((spm_xp_mutex_t*)mutex) == SPM_XP_SUCCESS) {
        printf("child: unexpectedly acquired mutex immediately\n");
        spm_xp_mutex_unlock((spm_xp_mutex_t*)mutex);
        spm_xp_mutex_destroy((spm_xp_mutex_t*)mutex);
        spm_ip_delete_shm_mgr(&mgr);
        return 4;
    }

    printf("child: could not acquire mutex immediately (expected). Waiting for release...\n");

    /* Now block to acquire (use spm_ip_mutex_lock which blocks) */
    if (spm_ip_mutex_lock(mutex) != SPM_IP_SUCCESS) {
        printf("child: failed to lock mutex after waiting\n");
        spm_xp_mutex_destroy((spm_xp_mutex_t*)mutex);
        spm_ip_delete_shm_mgr(&mgr);
        return 5;
    }

    printf("child: acquired mutex after parent released it\n");
    spm_ip_mutex_unlock(mutex);

    spm_xp_mutex_destroy((spm_xp_mutex_t*)mutex);
    spm_ip_delete_shm_mgr(&mgr);
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "child") == 0) {
        return run_child();
    }

    /* Parent path: create shm and named mutex, lock, then spawn child */
    spm_ip_shm_mgr_t* mgr = NULL;
    if (spm_ip_create_shm(&mgr, SHM_NAME, 4096) != SPM_IP_SUCCESS || !mgr) {
        printf("parent: failed to create shm\n");
        return 1;
    }

    spm_ip_mutex_t* mutex = NULL;
    if (spm_ip_named_mutex_create(mgr, MUTEX_NAME, &mutex) != SPM_IP_SUCCESS || !mutex) {
        printf("parent: failed to create mutex\n");
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 1;
    }

    /* Parent locks mutex to simulate exclusive ownership */
    if (spm_ip_mutex_lock(mutex) != SPM_IP_SUCCESS) {
        printf("parent: failed to lock mutex\n");
        spm_xp_mutex_destroy((spm_xp_mutex_t*)mutex);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 1;
    }

    printf("parent: locked mutex, now spawning child process which will try to acquire it\n");

#if defined(_WIN32) || defined(_WIN64)
    /* Create child process passing "child" argument */
    char cmdline[512];
    snprintf(cmdline, sizeof(cmdline), "\"%s\" child", argv[0]);
    STARTUPINFOA si = {0};
    PROCESS_INFORMATION pi = {0};
    si.cb = sizeof(si);
    if (!CreateProcessA(NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        printf("parent: CreateProcess failed: %lu\n", GetLastError());
        spm_ip_mutex_unlock(mutex);
        spm_xp_mutex_destroy((spm_xp_mutex_t*)mutex);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 1;
    }

    /* Sleep briefly to let child attempt trylock */
    Sleep(1000);

    printf("parent: releasing mutex\n");
    spm_ip_mutex_unlock(mutex);

    /* Wait for child to exit and collect result */
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 0;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    printf("parent: child exited with code %lu\n", exit_code);

#else
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        spm_ip_mutex_unlock(mutex);
        spm_xp_mutex_destroy((spm_xp_mutex_t*)mutex);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 1;
    } else if (pid == 0) {
        /* Child process exec self with "child" arg */
        execlp(argv[0], argv[0], "child", (char*)NULL);
        perror("execlp");
        exit(2);
    } else {
        /* Parent: wait a bit to let child try immediate acquisition */
        sleep(1);
        printf("parent: releasing mutex\n");
        spm_ip_mutex_unlock(mutex);

        int status = 0;
        waitpid(pid, &status, 0);
        if (WIFEXITED(status)) {
            printf("parent: child exited with code %d\n", WEXITSTATUS(status));
        } else {
            printf("parent: child terminated abnormally\n");
        }
    }
#endif

    /* Cleanup */
    spm_xp_mutex_destroy((spm_xp_mutex_t*)mutex);
    spm_ip_destroy_shm(&mgr, SHM_NAME);

    return 0;
}
/*
 * tests/test_named_semaphore_small.c
 *
 * Minimal test: verify named semaphore is discoverable and usable across processes.
 *
 */

#ifdef _WIN32

#include <windows.h>
#include <process.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "spm_ip_shm.h"

static const char* SHM_NAME_WIN = "test_named_semaphore_small_shm";
static const char* SEM_NAME_WIN = "test_named_semaphore_small_sem";

/* Windows child: open shm, find named semaphore, signal ready via stdout, wait on semaphore */
static int child_process_win(void) {
    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_semaphore_t* sem = NULL;

    if (spm_ip_open_shm(&mgr, SHM_NAME_WIN) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child: spm_ip_open_shm failed\n");
        return 10;
    }
    if (spm_ip_named_semaphore_find(mgr, SEM_NAME_WIN, &sem) != SPM_IP_SUCCESS || sem == NULL) {
        fprintf(stderr, "child: spm_ip_named_semaphore_find failed\n");
        spm_ip_delete_shm_mgr(&mgr);
        return 11;
    }

    /* notify parent ready by writing one byte to stdout (parent redirects child's stdout) */
    DWORD written = 0;
    if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), "1", 1, &written, NULL) || written != 1) {
        fprintf(stderr, "child: WriteFile to stdout failed\n");
        spm_ip_delete_shm_mgr(&mgr);
        return 12;
    }

    /* wait on semaphore (should block until parent posts) */
    if (spm_ip_semaphore_wait(sem) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child: spm_ip_semaphore_wait failed\n");
        spm_ip_delete_shm_mgr(&mgr);
        return 13;
    }

    spm_ip_delete_shm_mgr(&mgr);
    return 0;
}

/* Windows parent: create shm/semaphore, spawn child with stdout->pipe, wait ready, post, wait child exit */
int main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "child") == 0) {
        return child_process_win();
    }

    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_semaphore_t* sem = NULL;
    size_t shm_size = 128 * 1024;
    int r;

    /* cleanup previous run if present */
    {
        spm_ip_shm_mgr_t* old = NULL;
        if (spm_ip_open_shm(&old, SHM_NAME_WIN) == SPM_IP_SUCCESS) {
            spm_ip_destroy_shm(&old, SHM_NAME_WIN);
            old = NULL;
        }
    }

    r = spm_ip_create_shm(&mgr, SHM_NAME_WIN, shm_size);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_create_shm failed\n");
        return 1;
    }

    if (spm_ip_named_semaphore_create(mgr, SEM_NAME_WIN, &sem, 0) != SPM_IP_SUCCESS || sem == NULL) {
        fprintf(stderr, "parent: spm_ip_named_semaphore_create failed\n");
        spm_ip_destroy_shm(&mgr, SHM_NAME_WIN);
        return 2;
    }

    /* create anonymous pipe; child stdout -> write end */
    SECURITY_ATTRIBUTES sa;
    ZeroMemory(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = NULL;
    HANDLE readPipe = NULL, writePipe = NULL;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) {
        fprintf(stderr, "parent: CreatePipe failed (%lu)\n", GetLastError());
        spm_ip_named_semaphore_destroy(mgr, SEM_NAME_WIN);
        spm_ip_destroy_shm(&mgr, SHM_NAME_WIN);
        return 3;
    }

    /* make readPipe non-inheritable */
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags |= STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = writePipe;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);

    char exe_path[MAX_PATH];
    if (GetModuleFileNameA(NULL, exe_path, MAX_PATH) == 0) {
        fprintf(stderr, "parent: GetModuleFileNameA failed\n");
        CloseHandle(readPipe);
        CloseHandle(writePipe);
        spm_ip_named_semaphore_destroy(mgr, SEM_NAME_WIN);
        spm_ip_destroy_shm(&mgr, SHM_NAME_WIN);
        return 4;
    }

    char cmd[512];
    snprintf(cmd, sizeof(cmd), "\"%s\" child", exe_path);

    ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "parent: CreateProcess failed (%lu)\n", GetLastError());
        CloseHandle(readPipe);
        CloseHandle(writePipe);
        spm_ip_named_semaphore_destroy(mgr, SEM_NAME_WIN);
        spm_ip_destroy_shm(&mgr, SHM_NAME_WIN);
        return 5;
    }

    CloseHandle(writePipe);

    /* wait for child's readiness byte on readPipe */
    {
        char buf = 0;
        DWORD read = 0;
        if (!ReadFile(readPipe, &buf, 1, &read, NULL) || read != 1) {
            fprintf(stderr, "parent: ReadFile from pipe failed or timed out\n");
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
            CloseHandle(readPipe);
            spm_ip_named_semaphore_destroy(mgr, SEM_NAME_WIN);
            spm_ip_destroy_shm(&mgr, SHM_NAME_WIN);
            return 6;
        }
    }

    /* now post the semaphore to wake child */
    if (spm_ip_semaphore_post(sem) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_semaphore_post failed\n");
    }

    /* wait for child to exit */
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(readPipe);

    if (code != 0) {
        fprintf(stderr, "parent: child exited with code %lu\n", code);
        spm_ip_named_semaphore_destroy(mgr, SEM_NAME_WIN);
        spm_ip_destroy_shm(&mgr, SHM_NAME_WIN);
        return 7;
    }

    /* cleanup */
    if (spm_ip_named_semaphore_destroy(mgr, SEM_NAME_WIN) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_named_semaphore_destroy failed\n");
    }
    spm_ip_destroy_shm(&mgr, SHM_NAME_WIN);

    printf("test_named_semaphore_small: success\n");
    return 0;
}

#else

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <signal.h>
#include "spm_ip_shm.h"

static void child_alarm_handler(int signo) {
    (void)signo;
    fprintf(stderr, "child: alarm triggered (timeout while waiting on semaphore)\n");
    _exit(99);
}

static const char* SHM_NAME = "test_named_semaphore_small_shm";
static const char* SEM_NAME = "test_named_semaphore_small_sem";

static int child_process(int ready_fd) {
    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_semaphore_t* sem = NULL;
    int r;

    r = spm_ip_open_shm(&mgr, SHM_NAME);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "child: spm_ip_open_shm failed r=%d errno=%d:%s\n", r, errno, strerror(errno));
        _exit(10);
    }

    r = spm_ip_named_semaphore_find(mgr, SEM_NAME, &sem);
    if (r != SPM_IP_SUCCESS || sem == NULL) {
        fprintf(stderr, "child: spm_ip_named_semaphore_find failed r=%d\n", r);
        spm_ip_delete_shm_mgr(&mgr);
        _exit(11);
    }

    /* notify parent ready */
    {
        ssize_t wn = write(ready_fd, "1", 1);
        if (wn != 1) {
            fprintf(stderr, "child: write ready failed wn=%zd errno=%d\n", wn, errno);
            spm_ip_delete_shm_mgr(&mgr);
            _exit(12);
        }
    }

    /* wait on semaphore (should block until parent posts) */
    signal(SIGALRM, child_alarm_handler);
    alarm(10);
    r = spm_ip_semaphore_wait(sem);
    alarm(0);
    signal(SIGALRM, SIG_DFL);

    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "child: spm_ip_semaphore_wait failed r=%d\n", r);
        spm_ip_delete_shm_mgr(&mgr);
        _exit(13);
    }

    spm_ip_delete_shm_mgr(&mgr);
    close(ready_fd);
    _exit(0);
}

int main(void) {
    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_semaphore_t* sem = NULL;
    const size_t shm_size = 128 * 1024;

    /* cleanup previous run if present */
    {
        spm_ip_shm_mgr_t* old = NULL;
        if (spm_ip_open_shm(&old, SHM_NAME) == SPM_IP_SUCCESS) {
            spm_ip_destroy_shm(&old, SHM_NAME);
            old = NULL;
        }
    }

    if (spm_ip_create_shm(&mgr, SHM_NAME, shm_size) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_create_shm failed\n");
        return 1;
    }

    if (spm_ip_named_semaphore_create(mgr, SEM_NAME, &sem, 0) != SPM_IP_SUCCESS || sem == NULL) {
        fprintf(stderr, "parent: spm_ip_named_semaphore_create failed\n");
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 2;
    }

    int ready_pipe[2] = {-1,-1};
    if (pipe(ready_pipe) != 0) {
        fprintf(stderr, "parent: pipe() failed errno=%d\n", errno);
        spm_ip_named_semaphore_destroy(mgr, SEM_NAME);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 3;
    }

    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "parent: fork failed errno=%d\n", errno);
        close(ready_pipe[0]); close(ready_pipe[1]);
        spm_ip_named_semaphore_destroy(mgr, SEM_NAME);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 4;
    } else if (pid == 0) {
        close(ready_pipe[0]);
        int rchild = child_process(ready_pipe[1]);
        close(ready_pipe[1]);
        _exit(rchild);
    }

    /* parent */
    close(ready_pipe[1]);
    /* wait for child ready byte (timeout 5s) */
    fd_set rfds;
    struct timeval tv;
    FD_ZERO(&rfds);
    FD_SET(ready_pipe[0], &rfds);
    tv.tv_sec = 5; tv.tv_usec = 0;
    int sel = select(ready_pipe[0]+1, &rfds, NULL, NULL, &tv);
    if (sel <= 0) {
        fprintf(stderr, "parent: timeout or select error waiting child ready\n");
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        close(ready_pipe[0]);
        spm_ip_named_semaphore_destroy(mgr, SEM_NAME);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 5;
    }
    /* read ready byte */
    {
        char buf = 0;
        ssize_t rn = read(ready_pipe[0], &buf, 1);
        if (rn != 1) {
            fprintf(stderr, "parent: read failed rn=%zd errno=%d\n", rn, errno);
            kill(pid, SIGTERM);
            waitpid(pid, NULL, 0);
            close(ready_pipe[0]);
            spm_ip_named_semaphore_destroy(mgr, SEM_NAME);
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 6;
        }
    }

    /* now post the semaphore to wake child */
    if (spm_ip_semaphore_post(sem) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_semaphore_post failed\n");
    }

    /* wait for child exit */
    int status = 0;
    waitpid(pid, &status, 0);
    close(ready_pipe[0]);

    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "parent: child exited abnormally status=0x%x\n", status);
        spm_ip_named_semaphore_destroy(mgr, SEM_NAME);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 7;
    }

    /* cleanup */
    if (spm_ip_named_semaphore_destroy(mgr, SEM_NAME) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_named_semaphore_destroy failed\n");
    }
    spm_ip_destroy_shm(&mgr, SHM_NAME);

    printf("test_named_semaphore_small: success\n");
    return 0;
}

#endif
/*
 * tests/test_named_mutex_access.c
 *
 * 测试命名互斥量在进程间可访问性
 *
 * 测试步骤：
 *  - 父进程创建共享内存并创建命名互斥量
 *  - 父进程在创建后立即锁住互斥量
 *  - 父进程 fork 子进程
 *  - 子进程通过 spm_ip_open_shm + spm_ip_named_mutex_find 查找命名互斥量
 *  - 子进程写就绪字节并尝试 spm_ip_mutex_lock（应阻塞直到父进程解锁）
 *  - 父进程读取就绪字节后解锁互斥量，子进程被唤醒并获得锁
 *  - 子进程退出后父进程检查退出码判断测试是否成功
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#ifdef _WIN32

#include <windows.h>
#include <process.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "spm_ip_shm.h"

static const char* SHM_NAME_WIN = "test_named_mutex_shm";
static const char* MUTEX_NAME_WIN = "test_named_mutex_mutex";

/* Windows child: open shm, find named mutex, lock (will block until parent unlocks), then unlock and exit */
static int child_process_win(void) {
    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_mutex_t* mutex = NULL;
    DWORD pid = GetCurrentProcessId();

    if (spm_ip_open_shm(&mgr, SHM_NAME_WIN) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child (pid=%lu): spm_ip_open_shm failed\n", (unsigned long)pid);
        return 1;
    }
    if (spm_ip_named_mutex_find(mgr, MUTEX_NAME_WIN, &mutex) != SPM_IP_SUCCESS || mutex == NULL) {
        fprintf(stderr, "child (pid=%lu): spm_ip_named_mutex_find failed\n", (unsigned long)pid);
        spm_ip_delete_shm_mgr(&mgr);
        return 2;
    }

    /* notify parent ready by writing one byte to stdout (parent redirects child's stdout) */
    {
        DWORD written = 0;
        if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), "1", 1, &written, NULL) || written != 1) {
            fprintf(stderr, "child (pid=%lu): WriteFile to stdout failed\n", (unsigned long)pid);
            spm_ip_delete_shm_mgr(&mgr);
            return 3;
        }
    }

    /* attempt to lock mutex (should block until parent unlocks) */
    if (spm_ip_mutex_lock(mutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child (pid=%lu): spm_ip_mutex_lock failed\n", (unsigned long)pid);
        spm_ip_delete_shm_mgr(&mgr);
        return 4;
    }

    /* acquired; unlock and exit */
    if (spm_ip_mutex_unlock(mutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child (pid=%lu): spm_ip_mutex_unlock failed\n", (unsigned long)pid);
        spm_ip_delete_shm_mgr(&mgr);
        return 5;
    }

    spm_ip_delete_shm_mgr(&mgr);
    return 0;
}

int main(int argc, char** argv) {
    /* child mode */
    if (argc > 1 && strcmp(argv[1], "child") == 0) {
        return child_process_win();
    }

    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_mutex_t* mutex = NULL;
    size_t shm_size = 1024 * 1024;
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

    if (spm_ip_named_mutex_create(mgr, MUTEX_NAME_WIN, &mutex) != SPM_IP_SUCCESS || mutex == NULL) {
        fprintf(stderr, "parent: spm_ip_named_mutex_create failed\n");
        spm_ip_destroy_shm(&mgr, SHM_NAME_WIN);
        return 2;
    }

    /* lock mutex to ensure child will block attempting to lock it */
    r = spm_ip_mutex_lock(mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_mutex_lock returned %d\n", r);
        spm_ip_named_mutex_destroy(mgr, MUTEX_NAME_WIN);
        spm_ip_destroy_shm(&mgr, SHM_NAME_WIN);
        return 3;
    }

    /* create anonymous pipe; child's stdout -> write end */
    SECURITY_ATTRIBUTES sa;
    ZeroMemory(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = NULL;
    HANDLE readPipe = NULL, writePipe = NULL;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) {
        fprintf(stderr, "parent: CreatePipe failed (%lu)\n", GetLastError());
        spm_ip_mutex_unlock(mutex);
        spm_ip_named_mutex_destroy(mgr, MUTEX_NAME_WIN);
        spm_ip_destroy_shm(&mgr, SHM_NAME_WIN);
        return 4;
    }

    /* make readPipe non-inheritable so only child inherits write end */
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
        spm_ip_mutex_unlock(mutex);
        spm_ip_named_mutex_destroy(mgr, MUTEX_NAME_WIN);
        spm_ip_destroy_shm(&mgr, SHM_NAME_WIN);
        return 5;
    }

    char cmd[512];
    snprintf(cmd, sizeof(cmd), "\"%s\" child", exe_path);

    ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "parent: CreateProcess failed (%lu)\n", GetLastError());
        CloseHandle(readPipe);
        CloseHandle(writePipe);
        spm_ip_mutex_unlock(mutex);
        spm_ip_named_mutex_destroy(mgr, MUTEX_NAME_WIN);
        spm_ip_destroy_shm(&mgr, SHM_NAME_WIN);
        return 6;
    }

    /* parent no longer needs writePipe handle */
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
            spm_ip_mutex_unlock(mutex);
            spm_ip_named_mutex_destroy(mgr, MUTEX_NAME_WIN);
            spm_ip_destroy_shm(&mgr, SHM_NAME_WIN);
            return 7;
        }
    }

    /* unlock mutex to allow child to acquire it */
    if (spm_ip_mutex_unlock(mutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_mutex_unlock failed\n");
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
        CloseHandle(readPipe);
        spm_ip_named_mutex_destroy(mgr, MUTEX_NAME_WIN);
        spm_ip_destroy_shm(&mgr, SHM_NAME_WIN);
        return 8;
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
        spm_ip_named_mutex_destroy(mgr, MUTEX_NAME_WIN);
        spm_ip_destroy_shm(&mgr, SHM_NAME_WIN);
        return 9;
    }

    /* cleanup */
    if (spm_ip_named_mutex_destroy(mgr, MUTEX_NAME_WIN) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_named_mutex_destroy failed\n");
    }
    spm_ip_destroy_shm(&mgr, SHM_NAME_WIN);

    printf("named mutex cross-process test completed successfully\n");
    return 0;
}

#else

#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <signal.h>
#include "spm_ip_shm.h"

static void child_alarm_handler(int signo) {
    (void)signo;
    fprintf(stderr, "child: alarm triggered (timeout while waiting on mutex)\n");
    _exit(99);
}

static const char* SHM_NAME = "test_named_mutex_shm";
static const char* MUTEX_NAME = "test_named_mutex_mutex";

static int child_process(int ready_fd) {
    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_mutex_t* mutex = NULL;
    int r;

    r = spm_ip_open_shm(&mgr, SHM_NAME);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "child: spm_ip_open_shm returned %d (errno=%d:%s)\n", r, errno, strerror(errno));
        return 1;
    }

    r = spm_ip_named_mutex_find(mgr, MUTEX_NAME, &mutex);
    if (r != SPM_IP_SUCCESS || mutex == NULL) {
        fprintf(stderr, "child: spm_ip_named_mutex_find returned %d\n", r);
        spm_ip_delete_shm_mgr(&mgr);
        return 2;
    }

    /* 通知父进程已准备就绪并将尝试获取互斥量（应阻塞） */
    {
        ssize_t wn = write(ready_fd, "1", 1);
        if (wn != 1) {
            fprintf(stderr, "child: write ready_pipe failed (wn=%zd, errno=%d)\n", wn, errno);
            spm_ip_delete_shm_mgr(&mgr);
            return 3;
        }
    }

    printf("child: attempting to lock named mutex (will block until parent unlocks)\n");
    signal(SIGALRM, child_alarm_handler);
    alarm(10);

    r = spm_ip_mutex_lock(mutex);

    alarm(0);
    signal(SIGALRM, SIG_DFL);

    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "child: spm_ip_mutex_lock returned %d\n", r);
        spm_ip_delete_shm_mgr(&mgr);
        return 4;
    }

    printf("child: acquired mutex, unlocking and exiting\n");
    r = spm_ip_mutex_unlock(mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "child: spm_ip_mutex_unlock returned %d\n", r);
        spm_ip_delete_shm_mgr(&mgr);
        return 5;
    }

    spm_ip_delete_shm_mgr(&mgr);
    close(ready_fd);
    return 0;
}

int main(void) {
    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_mutex_t* mutex = NULL;
    size_t shm_size = 1024*1024;
    int r;

    r = spm_ip_create_shm(&mgr, SHM_NAME, shm_size);
    if (r != SPM_IP_SUCCESS) {
        int saved_errno = errno;
        int r2 = spm_ip_open_shm(&mgr, SHM_NAME);
        if (r2 != SPM_IP_SUCCESS) {
            fprintf(stderr, "parent: spm_ip_create_shm returned %d (errno=%d:%s), spm_ip_open_shm returned %d\n",
                    r, saved_errno, (saved_errno ? strerror(saved_errno) : "no errno"), r2);
            return 1;
        }
    }

    r = spm_ip_named_mutex_create(mgr, MUTEX_NAME, &mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_named_mutex_create returned %d\n", r);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 2;
    }

    /* 父进程锁住互斥量，确保子进程在尝试锁时会阻塞 */
    r = spm_ip_mutex_lock(mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_mutex_lock returned %d\n", r);
        spm_ip_named_mutex_destroy(mgr, MUTEX_NAME);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 3;
    }

    int ready_pipe[2] = {-1,-1};
    if (pipe(ready_pipe) != 0) {
        fprintf(stderr, "parent: pipe() failed errno=%d\n", errno);
        spm_ip_mutex_unlock(mutex);
        spm_ip_named_mutex_destroy(mgr, MUTEX_NAME);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 4;
    }

    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "parent: fork failed errno=%d\n", errno);
        close(ready_pipe[0]); close(ready_pipe[1]);
        spm_ip_mutex_unlock(mutex);
        spm_ip_named_mutex_destroy(mgr, MUTEX_NAME);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 5;
    } else if (pid == 0) {
        close(ready_pipe[0]);
        int child_result = child_process(ready_pipe[1]);
        close(ready_pipe[1]);
        exit(child_result);
    }

    /* 父进程 */
    close(ready_pipe[1]);
    /* 等待子进程写就绪信号 */
    fd_set rfds;
    struct timeval tv;
    FD_ZERO(&rfds);
    FD_SET(ready_pipe[0], &rfds);
    tv.tv_sec = 5; tv.tv_usec = 0;
    int sel = select(ready_pipe[0]+1, &rfds, NULL, NULL, &tv);
    if (sel == 0) {
        fprintf(stderr, "parent: timeout waiting for child ready signal\n");
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        close(ready_pipe[0]);
        spm_ip_mutex_unlock(mutex);
        spm_ip_named_mutex_destroy(mgr, MUTEX_NAME);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 6;
    } else if (sel < 0) {
        fprintf(stderr, "parent: select failed errno=%d:%s\n", errno, strerror(errno));
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        close(ready_pipe[0]);
        spm_ip_mutex_unlock(mutex);
        spm_ip_named_mutex_destroy(mgr, MUTEX_NAME);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 7;
    } else {
        char buf=0;
        ssize_t rn = read(ready_pipe[0], &buf, 1);
        if (rn != 1) {
            fprintf(stderr, "parent: read failed rn=%zd errno=%d\n", rn, errno);
            kill(pid, SIGTERM);
            waitpid(pid, NULL, 0);
            close(ready_pipe[0]);
            spm_ip_mutex_unlock(mutex);
            spm_ip_named_mutex_destroy(mgr, MUTEX_NAME);
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 8;
        }
    }

    printf("parent: child ready; unlocking mutex to allow child to acquire it\n");
    r = spm_ip_mutex_unlock(mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_mutex_unlock returned %d\n", r);
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        close(ready_pipe[0]);
        spm_ip_named_mutex_destroy(mgr, MUTEX_NAME);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 9;
    }

    close(ready_pipe[0]);

    /* 等待子进程退出，带超时轮询 */
    int status=0; int waited=0;
    while (1) {
        pid_t w = waitpid(pid, &status, WNOHANG);
        if (w == pid) break;
        else if (w == 0) {
            if (waited>=10) {
                fprintf(stderr, "parent: child did not exit, killing\n");
                kill(pid, SIGKILL);
                waitpid(pid, &status, 0);
                break;
            }
            sleep(1); waited++; continue;
        } else {
            fprintf(stderr, "parent: waitpid failed errno=%d:%s\n", errno, strerror(errno));
            spm_ip_named_mutex_destroy(mgr, MUTEX_NAME);
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 10;
        }
    }

    if (WIFEXITED(status)) {
        int exit_code = WEXITSTATUS(status);
        if (exit_code == 0) {
            printf("parent: child exited successfully (code=%d)\n", exit_code);
        } else {
            fprintf(stderr, "parent: child failed with exit code=%d\n", exit_code);
            spm_ip_named_mutex_destroy(mgr, MUTEX_NAME);
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 11;
        }
    } else {
        fprintf(stderr, "parent: child did not exit normally (status=%d)\n", status);
        spm_ip_named_mutex_destroy(mgr, MUTEX_NAME);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 12;
    }

    printf("parent: cleaning up\n");
    /* Destroy named mutex explicitly before tearing down shared memory (best-effort) */
    r = spm_ip_named_mutex_destroy(mgr, MUTEX_NAME);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_named_mutex_destroy returned %d (continuing cleanup)\n", r);
    }
    r = spm_ip_destroy_shm(&mgr, SHM_NAME);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_destroy_shm returned %d\n", r);
        return 13;
    }

    printf("named mutex cross-process test completed successfully\n");
    return 0;
}

#endif
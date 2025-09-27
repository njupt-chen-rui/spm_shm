/*
 * tests/test_condvar_crossproc.c
 *
 * 跨进程条件变量测试用例
 *
 * 测试目标：
 *  - 验证条件变量在子进程中等待、父进程通知后被唤醒的行为
 *  - 使用fork继承的互斥锁和条件变量指针，避免依赖命名查找机制（POSIX）
 *  - 在 Windows 下使用命名查找并通过 CreateProcess 启动子进程，同时使用匿名 pipe 进行就绪同步
 *  - 适用于POSIX和Windows环境
 *
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#ifdef _WIN32
#include <windows.h>
#include <process.h>
#include <assert.h>
#else
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <signal.h>
#endif

#include "spm_ip_shm.h"

/* 简单的子进程超时处理器：如果 child 在 condition_wait 中超时，
 * 该处理器会被触发并直接退出子进程（便于诊断）。
 */
#ifndef _WIN32
static void child_alarm_handler(int signo) {
    (void)signo;
    fprintf(stderr, "child: alarm triggered (timeout while waiting on condition)\n");
    _exit(99);
}
#endif

static const char* SHM_NAME = "test_condvar_shm_v2";
static const char* MUTEX_NAME = "test_condvar_mutex_v2";
static const char* COND_NAME = "test_condvar_cond_v2";

/*
 * POSIX 子进程逻辑（使用 fork 继承的 mutex/cond 指针）：
 *  - 在进入 condition_wait 之前，先锁住 mutex
 *  - 向父进程写入就绪信号（通过 ready_fd）
 *  - 调用 condition_wait 等待被唤醒
 *  - 解锁并退出
 */
#ifndef _WIN32
static int child_process(spm_ip_mutex_t* mutex, spm_ip_condition_t* cond, int ready_fd) {
    printf("child: about to lock mutex and wait on condition\n");

    int r = spm_ip_mutex_lock(mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "child: spm_ip_mutex_lock returned %d\n", r);
        return 4;
    }

    printf("child: mutex locked, notifying parent that I'm ready to wait\n");

    /* 向父进程写入一个字节表示已准备好进入 wait（在调用 condition_wait 之前） */
    {
        ssize_t wn = write(ready_fd, "1", 1);
        if (wn != 1) {
            fprintf(stderr, "child: write ready_pipe failed (wn=%zd, errno=%d)\n", wn, errno);
            /* 尝试解锁并退出 */
            int r2 = spm_ip_mutex_unlock(mutex);
            if (r2 != SPM_IP_SUCCESS) {
                fprintf(stderr, "child: spm_ip_mutex_unlock returned %d\n", r2);
            }
            return 5;
        }
    }

    printf("child: entering condition_wait\n");

    /* 为了避免子进程在 condition_wait 中无限阻塞，安装 alarm 超时处理（可帮助定位死锁） */
    signal(SIGALRM, child_alarm_handler);
    alarm(10); /* 10 秒超时 */

    r = spm_ip_condition_wait(cond, mutex);

    /* 取消 alarm（如果已被唤醒则取消超时） */
    alarm(0);
    signal(SIGALRM, SIG_DFL);

    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "child: spm_ip_condition_wait returned %d\n", r);
        /* 解锁后退出 */
        int r2 = spm_ip_mutex_unlock(mutex);
        if (r2 != SPM_IP_SUCCESS) {
            fprintf(stderr, "child: spm_ip_mutex_unlock returned %d\n", r2);
        }
        return 6;
    }

    printf("child: condition signaled, unlocking mutex\n");
    r = spm_ip_mutex_unlock(mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "child: spm_ip_mutex_unlock returned %d\n", r);
        return 7;
    }

    /* 关闭写端（礼貌性） */
    close(ready_fd);

    printf("child: exiting successfully\n");
    return 0;
}
#endif

/*
 * Windows 子进程逻辑（单独的 child 模式）：
 *  - Open shared memory by name
 *  - find named mutex and named condition by name
 *  - lock mutex, write a byte to stdout (parent redirects child's stdout to pipe write end)
 *  - wait on condition, then unlock and exit
 */
#ifdef _WIN32
static int child_process_win(void) {
    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_mutex_t* mutex = NULL;
    spm_ip_condition_t* cond = NULL;
    DWORD pid = GetCurrentProcessId();

    if (spm_ip_open_shm(&mgr, SHM_NAME) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child (pid=%u): spm_ip_open_shm failed\n", (unsigned)pid);
        return 1;
    }

    if (spm_ip_named_mutex_find(mgr, MUTEX_NAME, &mutex) != SPM_IP_SUCCESS || mutex == NULL) {
        fprintf(stderr, "child (pid=%u): spm_ip_named_mutex_find failed\n", (unsigned)pid);
        spm_ip_delete_shm_mgr(&mgr);
        return 2;
    }
    if (spm_ip_named_condition_find(mgr, COND_NAME, &cond) != SPM_IP_SUCCESS || cond == NULL) {
        fprintf(stderr, "child (pid=%u): spm_ip_named_condition_find failed\n", (unsigned)pid);
        spm_ip_delete_shm_mgr(&mgr);
        return 3;
    }

    printf("child (pid=%u): found named mutex/cond, locking mutex and preparing to wait\n", (unsigned)pid);

    if (spm_ip_mutex_lock(mutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child (pid=%u): spm_ip_mutex_lock failed\n", (unsigned)pid);
        spm_ip_delete_shm_mgr(&mgr);
        return 4;
    }

    /* notify parent via stdout (parent redirected child's stdout to pipe write end) */
    {
        DWORD written = 0;
        if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), "1", 1, &written, NULL) || written != 1) {
            fprintf(stderr, "child (pid=%u): WriteFile to stdout failed\n", (unsigned)pid);
            spm_ip_mutex_unlock(mutex);
            spm_ip_delete_shm_mgr(&mgr);
            return 5;
        }
    }

    /* Wait on condition */
    if (spm_ip_condition_wait(cond, mutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child (pid=%u): spm_ip_condition_wait failed\n", (unsigned)pid);
        spm_ip_mutex_unlock(mutex);
        spm_ip_delete_shm_mgr(&mgr);
        return 6;
    }

    if (spm_ip_mutex_unlock(mutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "child (pid=%u): spm_ip_mutex_unlock failed\n", (unsigned)pid);
        spm_ip_delete_shm_mgr(&mgr);
        return 7;
    }

    spm_ip_delete_shm_mgr(&mgr);
    return 0;
}
#endif

int main(int argc, char** argv) {
#ifdef _WIN32
    /* Support child mode when launched as a separate process */
    if (argc >= 2 && strcmp(argv[1], "child") == 0) {
        return child_process_win();
    }
    /* Windows parent: create shm and named objects, spawn child with stdout redirected to pipe */
    spm_ip_shm_mgr_t* mgr = NULL;
    size_t shm_size = 1024 * 1024; /* 1MB */
    int r;

    r = spm_ip_create_shm(&mgr, SHM_NAME, shm_size);
    if (r != SPM_IP_SUCCESS) {
        int r2 = spm_ip_open_shm(&mgr, SHM_NAME);
        if (r2 != SPM_IP_SUCCESS) {
            fprintf(stderr, "parent: spm_ip_create_shm returned %d and spm_ip_open_shm returned %d\n", r, r2);
            return 1;
        }
    }

    spm_ip_mutex_t* mutex = NULL;
    r = spm_ip_named_mutex_create(mgr, MUTEX_NAME, &mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_named_mutex_create returned %d\n", r);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 2;
    }

    spm_ip_condition_t* cond = NULL;
    r = spm_ip_named_condition_create(mgr, COND_NAME, &cond);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_named_condition_create returned %d\n", r);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 3;
    }

    /* create anonymous pipe; child's stdout will be the write end */
    SECURITY_ATTRIBUTES sa;
    ZeroMemory(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = NULL;
    HANDLE readPipe = NULL;
    HANDLE writePipe = NULL;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) {
        fprintf(stderr, "parent: CreatePipe failed (%lu)\n", GetLastError());
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 4;
    }

    /* Ensure read handle is not inheritable */
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    /* spawn child process with stdout redirected to writePipe */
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
        CloseHandle(readPipe); CloseHandle(writePipe);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 5;
    }

    char cmd[512];
    snprintf(cmd, sizeof(cmd), "\"%s\" child", exe_path);

    ZeroMemory(&pi, sizeof(pi));
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "parent: CreateProcess failed (%lu)\n", GetLastError());
        CloseHandle(readPipe); CloseHandle(writePipe);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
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
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 7;
        }
    }

    /* now perform notify while holding mutex */
    if (spm_ip_mutex_lock(mutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_mutex_lock returned error\n");
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
        CloseHandle(readPipe);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 8;
    }

    if (spm_ip_condition_notify_all(cond) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_condition_notify_all returned error\n");
        spm_ip_mutex_unlock(mutex);
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
        CloseHandle(readPipe);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 9;
    }
    spm_ip_mutex_unlock(mutex);

    /* wait for child to exit */
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(readPipe);

    if (code != 0) {
        fprintf(stderr, "parent: child exited with code %lu\n", code);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 10;
    }

    /* cleanup */
    if (spm_ip_destroy_shm(&mgr, SHM_NAME) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_destroy_shm failed\n");
        return 11;
    }
    printf("parent: test completed successfully\n");
    return 0;

#else

    /* POSIX path: create shm, named objects, fork, use pipe for readiness sync */
    spm_ip_shm_mgr_t* mgr = NULL;
    size_t shm_size = 1024 * 1024;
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

    spm_ip_mutex_t* mutex = NULL;
    r = spm_ip_named_mutex_create(mgr, MUTEX_NAME, &mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_named_mutex_create returned %d\n", r);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 2;
    }

    spm_ip_condition_t* cond = NULL;
    r = spm_ip_named_condition_create(mgr, COND_NAME, &cond);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_named_condition_create returned %d\n", r);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 3;
    }

    int ready_pipe[2];
    if (pipe(ready_pipe) != 0) {
        fprintf(stderr, "parent: pipe() failed errno=%d\n", errno);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 4;
    }

    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "parent: fork failed errno=%d\n", errno);
        close(ready_pipe[0]); close(ready_pipe[1]);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 5;
    } else if (pid == 0) {
        /* child: close read end and run child_process using inherited mutex/cond */
        close(ready_pipe[0]);
        int child_result = child_process(mutex, cond, ready_pipe[1]);
        close(ready_pipe[1]);
        exit(child_result);
    }

    /* parent: close write end, wait for child's readiness */
    close(ready_pipe[1]);
    char buf = 0;
    ssize_t rn = read(ready_pipe[0], &buf, 1);
    if (rn != 1) {
        fprintf(stderr, "parent: read from ready_pipe failed (rn=%zd, errno=%d:%s)\n", rn, errno, strerror(errno));
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        close(ready_pipe[0]);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 6;
    }

    /* notify while holding mutex */
    r = spm_ip_mutex_lock(mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_mutex_lock returned %d\n", r);
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        close(ready_pipe[0]);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 7;
    }

    r = spm_ip_condition_notify_all(cond);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_condition_notify_all returned %d\n", r);
        spm_ip_mutex_unlock(mutex);
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        close(ready_pipe[0]);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 8;
    }

    r = spm_ip_mutex_unlock(mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_mutex_unlock returned %d\n", r);
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        close(ready_pipe[0]);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 9;
    }

    close(ready_pipe[0]);

    /* wait for child exit with timeout protection */
    int status = 0;
    int waited = 0;
    while (1) {
        pid_t w = waitpid(pid, &status, WNOHANG);
        if (w == pid) break;
        else if (w == 0) {
            if (waited >= 10) {
                fprintf(stderr, "parent: child did not exit after %d seconds, killing\n", waited);
                kill(pid, SIGKILL);
                waitpid(pid, &status, 0);
                break;
            }
            sleep(1);
            waited++;
            continue;
        } else {
            fprintf(stderr, "parent: waitpid failed errno=%d:%s\n", errno, strerror(errno));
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
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 11;
        }
    } else {
        fprintf(stderr, "parent: child did not exit normally (status=%d)\n", status);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 12;
    }

    printf("parent: cleaning up\n");
    r = spm_ip_destroy_shm(&mgr, SHM_NAME);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_destroy_shm returned %d\n", r);
        return 13;
    }

    printf("parent: test completed successfully\n");
    return 0;
#endif
}
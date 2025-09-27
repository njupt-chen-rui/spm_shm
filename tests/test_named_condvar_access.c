/*
 * tests/test_named_condvar_access.c
 *
 * 测试命名条件变量在进程间可访问性
 *
 * 测试步骤：
 *  - 父进程创建共享内存并创建命名互斥量与命名条件变量
 *  - 父进程 fork/Spawn 子进程
 *  - 子进程通过 spm_ip_open_shm + spm_ip_named_*_find 查找命名的互斥量和条件变量
 *  - 子进程在锁住互斥量后向父进程写就绪字节并调用 spm_ip_condition_wait
 *  - 父进程读取就绪字节后调用 spm_ip_condition_notify_all 唤醒子进程
 *  - 子进程被唤醒后解锁并退出，父进程检查退出码判断测试是否成功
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

static const char* SHM_NAME = "test_named_condvar_shm";
static const char* MUTEX_NAME = "test_named_condvar_mutex";
static const char* COND_NAME = "test_named_condvar_cond";

#ifndef _WIN32
static void child_alarm_handler(int signo) {
    (void)signo;
    fprintf(stderr, "child: alarm triggered (timeout while waiting on condition)\n");
    _exit(99);
}
#endif

#ifdef _WIN32

/* Windows child: open shm, find named mutex/cond, lock, signal ready via stdout, wait on cond
 *
 * Augmented logs added to help Windows debugging:
 * - print pointer values returned by spm_ip_open_shm / find calls
 * - print WaitForSingleObject result (if underlying implementation uses OS handles)
 */
static int child_process_win(void) {
    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_mutex_t* mutex = NULL;
    spm_ip_condition_t* cond = NULL;
    DWORD pid = GetCurrentProcessId();

    fprintf(stderr, "child (pid=%u): started\n", (unsigned)pid);

    int r = spm_ip_open_shm(&mgr, SHM_NAME);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "child (pid=%u): spm_ip_open_shm failed r=%d\n", (unsigned)pid, r);
        return 1;
    } else {
        fprintf(stderr, "child (pid=%u): spm_ip_open_shm OK (mgr=%p)\n", (unsigned)pid, (void*)mgr);
    }

    r = spm_ip_named_mutex_find(mgr, MUTEX_NAME, &mutex);
    if (r != SPM_IP_SUCCESS || mutex == NULL) {
        fprintf(stderr, "child (pid=%u): spm_ip_named_mutex_find failed r=%d mutex=%p\n", (unsigned)pid, r, (void*)mutex);
        spm_ip_delete_shm_mgr(&mgr);
        return 2;
    } else {
        fprintf(stderr, "child (pid=%u): named mutex found (mutex=%p)\n", (unsigned)pid, (void*)mutex);
    }

    r = spm_ip_named_condition_find(mgr, COND_NAME, &cond);
    if (r != SPM_IP_SUCCESS || cond == NULL) {
        fprintf(stderr, "child (pid=%u): spm_ip_named_condition_find failed r=%d cond=%p\n", (unsigned)pid, r, (void*)cond);
        spm_ip_delete_shm_mgr(&mgr);
        return 3;
    } else {
        fprintf(stderr, "child (pid=%u): named condition found (cond=%p)\n", (unsigned)pid, (void*)cond);
    }

    r = spm_ip_mutex_lock(mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "child (pid=%u): spm_ip_mutex_lock failed r=%d\n", (unsigned)pid, r);
        spm_ip_delete_shm_mgr(&mgr);
        return 4;
    } else {
        fprintf(stderr, "child (pid=%u): mutex locked, about to signal parent (mutex=%p)\n", (unsigned)pid, (void*)mutex);
    }

    /* notify parent via stdout (parent redirects child's stdout to a pipe) */
    {
        DWORD written = 0;
        BOOL w = WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), "1", 1, &written, NULL);
        if (!w || written != 1) {
            DWORD gle = GetLastError();
            fprintf(stderr, "child (pid=%u): WriteFile to stdout failed written=%u w=%d GetLastError=%lu\n",
                    (unsigned)pid, (unsigned)written, (int)w, (unsigned long)gle);
            spm_ip_mutex_unlock(mutex);
            spm_ip_delete_shm_mgr(&mgr);
            return 5;
        } else {
            fprintf(stderr, "child (pid=%u): wrote readiness byte to stdout\n", (unsigned)pid);
        }
    }

    /* wait on condition */
    r = spm_ip_condition_wait(cond, mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "child (pid=%u): spm_ip_condition_wait failed r=%d\n", (unsigned)pid, r);
        spm_ip_mutex_unlock(mutex);
        spm_ip_delete_shm_mgr(&mgr);
        return 6;
    } else {
        fprintf(stderr, "child (pid=%u): condition wait returned SUCCESS\n", (unsigned)pid);
    }

    r = spm_ip_mutex_unlock(mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "child (pid=%u): spm_ip_mutex_unlock failed r=%d\n", (unsigned)pid, r);
        spm_ip_delete_shm_mgr(&mgr);
        return 7;
    }

    spm_ip_delete_shm_mgr(&mgr);
    fprintf(stderr, "child (pid=%u): exiting success\n", (unsigned)pid);
    return 0;
}

/* Windows parent: create shm + named objects, spawn child with stdout->pipe, wait for ready then notify
 *
 * Changes:
 *  - enforce single-run by creating a global named OS mutex to avoid multiple concurrent/looped runs
 *  - emit extra debug logs with pointer values for created/opened objects
 */
int main(int argc, char** argv) {
    /* child mode: invoked as "<exe> child" */
    if (argc > 1 && strcmp(argv[1], "child") == 0) {
        fprintf(stderr, "child: entered child mode argv[0]=%s argv[1]=%s argc=%d\n",
                argv[0] ? argv[0] : "(null)", argv[1] ? argv[1] : "(null)", argc);
        return child_process_win();
    }

    /* Single-run guard disabled during diagnostics:
     * Previously this test created a global named mutex to avoid multiple concurrent
     * runs (CreateMutexA("Global\\spm_ip_named_condvar_test_once")). That guard caused
     * the parent to exit early when another instance was detected and made the parent
     * ReadFile see read=0 (child closed pipe early). For diagnostic runs we disable
     * the guard so the parent will wait for the child readiness byte and produce full logs.
     *
     * If you want to re-enable the single-run guard later, restore the CreateMutexA block above.
     */
    (void)0;

    spm_ip_shm_mgr_t* mgr = NULL;
    size_t shm_size = 1024 * 1024;
    int r;

    r = spm_ip_create_shm(&mgr, SHM_NAME, shm_size);
    if (r != SPM_IP_SUCCESS) {
        int r2 = spm_ip_open_shm(&mgr, SHM_NAME);
        if (r2 != SPM_IP_SUCCESS) {
            fprintf(stderr, "parent: create_shm failed r=%d open_shm r2=%d\n", r, r2);
            return 1;
        } else {
            fprintf(stderr, "parent: spm_ip_open_shm succeeded r2=%d\n", r2);
        }
    } else {
        fprintf(stderr, "parent: spm_ip_create_shm succeeded\n");
    }

    spm_ip_mutex_t* mutex = NULL;
    r = spm_ip_named_mutex_create(mgr, MUTEX_NAME, &mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: named_mutex_create failed r=%d\n", r);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 2;
    } else {
        fprintf(stderr, "parent: named_mutex_create succeeded\n");
    }

    spm_ip_condition_t* cond = NULL;
    r = spm_ip_named_condition_create(mgr, COND_NAME, &cond);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: named_condition_create failed r=%d\n", r);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 3;
    } else {
        fprintf(stderr, "parent: named_condition_create succeeded\n");
    }

    /* create anonymous pipe; child stdout -> write end */
    SECURITY_ATTRIBUTES sa;
    ZeroMemory(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = NULL;
    HANDLE readPipe = NULL, writePipe = NULL;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) {
        DWORD gle = GetLastError();
        fprintf(stderr, "parent: CreatePipe failed GetLastError=%lu\n", (unsigned long)gle);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 4;
    }
    /* make readPipe non-inheritable */
    if (!SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0)) {
        DWORD gle = GetLastError();
        fprintf(stderr, "parent: SetHandleInformation failed GetLastError=%lu\n", (unsigned long)gle);
        CloseHandle(readPipe);
        CloseHandle(writePipe);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 4;
    }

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
        DWORD gle = GetLastError();
        fprintf(stderr, "parent: GetModuleFileNameA failed GetLastError=%lu\n", (unsigned long)gle);
        CloseHandle(readPipe);
        CloseHandle(writePipe);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 5;
    }

    /* Use explicit application name + argv to ensure the child receives "child" as argv[1].
     * Some CreateProcessA callers that rely on a quoted command-line can fail to populate
     * argv correctly on certain shells/paths. Passing exe_path as lpApplicationName and
     * "child" as lpCommandLine is more robust.
     */
    char cmd[512];
    /* Build a writable command-line string containing the program path and "child".
     * Passing this as lpCommandLine ensures the child CRT receives argv[0] and argv[1]
     * reliably. CreateProcessA may modify the buffer, so it must be writable.
     */
    snprintf(cmd, sizeof(cmd), "\"%s\" child", exe_path);
    fprintf(stderr, "parent: spawn cmd=%s (exe=%s)\n", cmd, exe_path);
 
    ZeroMemory(&pi, sizeof(pi));
    /* Pass exe_path as lpApplicationName and cmd (writable) as lpCommandLine so
     * the child process gets argv[0] == program and argv[1] == "child".
     */
    if (!CreateProcessA(exe_path, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        DWORD gle = GetLastError();
        fprintf(stderr, "parent: CreateProcess failed GetLastError=%lu\n", (unsigned long)gle);
        CloseHandle(readPipe);
        CloseHandle(writePipe);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 6;
    } else {
        fprintf(stderr, "parent: CreateProcess succeeded childPid=%lu\n", (unsigned long)pi.dwProcessId);
    }

    CloseHandle(writePipe);

    /* wait for child's readiness byte */
    {
        char buf = 0;
        DWORD read = 0;
        fprintf(stderr, "parent: waiting for child's readiness byte on pipe\n");
        if (!ReadFile(readPipe, &buf, 1, &read, NULL) || read != 1) {
            DWORD gle = GetLastError();
            fprintf(stderr, "parent: ReadFile from pipe failed read=%lu GetLastError=%lu\n", (unsigned long)read, (unsigned long)gle);
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
            CloseHandle(readPipe);
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 7;
        } else {
            fprintf(stderr, "parent: received readiness byte='%c'\n", buf);
        }
    }

    /* notify while holding mutex */
    r = spm_ip_mutex_lock(mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_mutex_lock returned error r=%d\n", r);
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
        CloseHandle(readPipe);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 8;
    }

    r = spm_ip_condition_notify_all(cond);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_condition_notify_all returned error r=%d\n", r);
        spm_ip_mutex_unlock(mutex);
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
        CloseHandle(readPipe);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 9;
    }
    spm_ip_mutex_unlock(mutex);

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

    if (spm_ip_destroy_shm(&mgr, SHM_NAME) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_destroy_shm failed\n");
        return 11;
    }

    printf("parent: test completed successfully\n");
    return 0;
}

#else

/* POSIX path */
int main(void) {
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
        /* child: open mgr and find named objects then lock and wait */
        close(ready_pipe[0]);
        spm_ip_shm_mgr_t* child_mgr = NULL;
        if (spm_ip_open_shm(&child_mgr, SHM_NAME) != SPM_IP_SUCCESS) {
            fprintf(stderr, "child: spm_ip_open_shm failed\n");
            _exit(10);
        }
        spm_ip_mutex_t* cmutex = NULL;
        if (spm_ip_named_mutex_find(child_mgr, MUTEX_NAME, &cmutex) != SPM_IP_SUCCESS || cmutex == NULL) {
            fprintf(stderr, "child: spm_ip_named_mutex_find failed\n");
            spm_ip_delete_shm_mgr(&child_mgr);
            _exit(11);
        }
        spm_ip_condition_t* ccond = NULL;
        if (spm_ip_named_condition_find(child_mgr, COND_NAME, &ccond) != SPM_IP_SUCCESS || ccond == NULL) {
            fprintf(stderr, "child: spm_ip_named_condition_find failed\n");
            spm_ip_delete_shm_mgr(&child_mgr);
            _exit(12);
        }
        /* lock, notify parent ready, then wait */
        if (spm_ip_mutex_lock(cmutex) != SPM_IP_SUCCESS) {
            fprintf(stderr, "child: spm_ip_mutex_lock failed\n");
            spm_ip_delete_shm_mgr(&child_mgr);
            _exit(13);
        }
        ssize_t wn = write(ready_pipe[1], "1", 1);
        if (wn != 1) {
            fprintf(stderr, "child: write ready_pipe failed\n");
            spm_ip_mutex_unlock(cmutex);
            spm_ip_delete_shm_mgr(&child_mgr);
            _exit(14);
        }
        signal(SIGALRM, child_alarm_handler);
        alarm(10);
        int wr = spm_ip_condition_wait(ccond, cmutex);
        alarm(0); signal(SIGALRM, SIG_DFL);
        if (wr != SPM_IP_SUCCESS) {
            fprintf(stderr, "child: spm_ip_condition_wait returned %d\n", wr);
            spm_ip_mutex_unlock(cmutex);
            spm_ip_delete_shm_mgr(&child_mgr);
            _exit(15);
        }
        if (spm_ip_mutex_unlock(cmutex) != SPM_IP_SUCCESS) {
            fprintf(stderr, "child: spm_ip_mutex_unlock returned error\n");
            spm_ip_delete_shm_mgr(&child_mgr);
            _exit(16);
        }
        spm_ip_delete_shm_mgr(&child_mgr);
        close(ready_pipe[1]);
        _exit(0);
    }

    /* parent: wait for child's ready byte */
    close(ready_pipe[1]);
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
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 6;
    } else if (sel < 0) {
        fprintf(stderr, "parent: select failed errno=%d:%s\n", errno, strerror(errno));
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        close(ready_pipe[0]);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 6;
    } else {
        char buf = 0;
        ssize_t rn = read(ready_pipe[0], &buf, 1);
        if (rn != 1) {
            fprintf(stderr, "parent: read failed rn=%zd errno=%d\n", rn, errno);
            kill(pid, SIGTERM);
            waitpid(pid, NULL, 0);
            close(ready_pipe[0]);
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 6;
        }
    }

    if (spm_ip_mutex_lock(mutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_mutex_lock returned %d\n", r);
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        close(ready_pipe[0]);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 7;
    }

    if (spm_ip_condition_notify_all(cond) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_condition_notify_all returned %d\n", r);
        spm_ip_mutex_unlock(mutex);
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        close(ready_pipe[0]);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 8;
    }

    if (spm_ip_mutex_unlock(mutex) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_mutex_unlock returned %d\n", r);
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        close(ready_pipe[0]);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 9;
    }

    close(ready_pipe[0]);

    int status = 0;
    int waited = 0;
    while (1) {
        pid_t w = waitpid(pid, &status, WNOHANG);
        if (w == pid) break;
        else if (w == 0) {
            if (waited >= 10) {
                fprintf(stderr, "parent: child did not exit, killing\n");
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

    if (spm_ip_destroy_shm(&mgr, SHM_NAME) != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_destroy_shm returned %d\n", r);
        return 13;
    }

    printf("parent: test completed successfully\n");
    return 0;
}
#endif
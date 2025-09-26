/*
 * tests/test_condvar_crossproc.c
 *
 * 跨进程条件变量测试用例
 *
 * 测试目标：
 *  - 验证条件变量在子进程中等待、父进程通知后被唤醒的行为
 *  - 使用fork继承的互斥锁和条件变量指针，避免依赖命名查找机制
 *  - 适用于POSIX环境（Linux）
 *
 * 说明：
 *  为了修复之前观察到的父进程过早发送 signal 导致的死锁/丢失信号问题，
 * 这里在父子 fork 之前创建一个匿名 pipe（ready_pipe）。子进程在获得
 * 锁并且即将进入 condition_wait 之前，通过向 pipe 写入一个字节通知父进程
 * “已进入等待准备阶段”。父进程在 fork 后阻塞读取该 pipe，直到收到子进程
 * 的就绪信号才执行 notify。这确保了等待/通知顺序可靠，从而避免父进程在
 * 子进程尚未真正进入等待队列时就进行 notify。
 *
 * 备注：子进程不再通过命名查找来获取互斥量/条件变量，而是直接使用 fork 继承的指针。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#ifdef _WIN32

int main(void) {
    printf("condition variable cross-process tests are POSIX-only; skipping on Windows\n");
    return 0;
}

#else

#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <signal.h>
#include "spm_ip_shm.h"

/* 简单的子进程超时处理器：如果 child 在 condition_wait 中超时，
 * 该处理器会被触发并直接退出子进程（便于诊断）。
 */
static void child_alarm_handler(int signo) {
    (void)signo;
    fprintf(stderr, "child: alarm triggered (timeout while waiting on condition)\n");
    _exit(99);
}

static const char* SHM_NAME = "test_condvar_shm_v2";
static const char* MUTEX_NAME = "test_condvar_mutex_v2";
static const char* COND_NAME = "test_condvar_cond_v2";

/*
 * child_process:
 *   - 在进入 condition_wait 之前，先锁住 mutex
 *   - 向父进程写入就绪信号（通过 ready_fd）
 *   - 调用 condition_wait 等待被唤醒
 *   - 解锁并退出
 *
 * ready_fd: 子进程用来告知父进程“已进入等待准备阶段”的 pipe 写端 fd
 */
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
    alarm(10); /* 10 秒超时（可调整） */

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

int main(void) {
    spm_ip_shm_mgr_t* mgr = NULL;
    size_t shm_size = 1024 * 1024; /* 1MB */
    int r;

    printf("parent: creating shared memory '%s'\n", SHM_NAME);
    r = spm_ip_create_shm(&mgr, SHM_NAME, shm_size);
    if (r != SPM_IP_SUCCESS) {
        /* attempt open existing mapping */
        int saved_errno = errno;
        int r2 = spm_ip_open_shm(&mgr, SHM_NAME);
        if (r2 != SPM_IP_SUCCESS) {
            fprintf(stderr, "parent: spm_ip_create_shm returned %d (errno=%d:%s), spm_ip_open_shm returned %d\n",
                    r, saved_errno, (saved_errno ? strerror(saved_errno) : "no errno"), r2);
            return 1;
        } else {
            fprintf(stderr, "parent: spm_ip_create_shm failed (%d) but spm_ip_open_shm succeeded (%d)\n", r, r2);
        }
    } else {
        fprintf(stderr, "parent: spm_ip_create_shm succeeded\n");
    }

    /* 创建命名互斥锁 */
    spm_ip_mutex_t* mutex = NULL;
    r = spm_ip_named_mutex_create(mgr, MUTEX_NAME, &mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_named_mutex_create returned %d\n", r);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 2;
    }

    /* 创建命名条件变量 */
    spm_ip_condition_t* cond = NULL;
    r = spm_ip_named_condition_create(mgr, COND_NAME, &cond);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_named_condition_create returned %d\n", r);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 3;
    }

    /*
     * 在 fork 之前创建匿名 pipe 用于父子就绪同步：
     * - 子进程在锁住 mutex 并即将调用 condition_wait 前写一个字节到 pipe（写端）
     * - 父进程在 fork 后阻塞读 pipe（读端），直到收到子进程的就绪信号
     *
     * 这样可以避免父进程在子进程尚未进入等待队列时就执行 notify 的竞态，进而避免死锁或丢失信号。
     */
    int ready_pipe[2] = {-1, -1};
    if (pipe(ready_pipe) != 0) {
        fprintf(stderr, "parent: pipe() failed errno=%d\n", errno);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 12;
    }

    printf("parent: mutex and condition created, forking child\n");

    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "parent: fork failed errno=%d\n", errno);
        close(ready_pipe[0]);
        close(ready_pipe[1]);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 4;
    } else if (pid == 0) {
        /* 子进程：使用继承的 mutex/cond 指针，写就绪信号，然后等待 */
        /* 关闭父端读端 */
        close(ready_pipe[0]);

        int child_result = child_process(mutex, cond, ready_pipe[1]);

        /* 如果 child_process 没有关闭写端，确保关闭 */
        close(ready_pipe[1]);
        exit(child_result);
    }

    /* 父进程 */
    /* 关闭子进程用的写端，只保留读端用于阻塞等待子进程就绪 */
    close(ready_pipe[1]);

    printf("parent: child PID=%d, waiting for child's ready signal on pipe\n", pid);

    /* 阻塞读取子进程的就绪字节（直到子进程在调用 condition_wait 之前写入）
     * 使用 select 实现超时，以避免父进程在极端情况下无限阻塞。
     */
    {
        fd_set rfds;
        struct timeval tv;
        FD_ZERO(&rfds);
        FD_SET(ready_pipe[0], &rfds);
        tv.tv_sec = 5;  /* 等待 5 秒超时，可根据需要调大 */
        tv.tv_usec = 0;

        int sel = select(ready_pipe[0] + 1, &rfds, NULL, NULL, &tv);
        if (sel == 0) {
            fprintf(stderr, "parent: timeout waiting for child ready signal (select timeout)\n");
            kill(pid, SIGTERM);
            waitpid(pid, NULL, 0);
            close(ready_pipe[0]);
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 13;
        } else if (sel < 0) {
            fprintf(stderr, "parent: select failed (errno=%d:%s)\n", errno, strerror(errno));
            kill(pid, SIGTERM);
            waitpid(pid, NULL, 0);
            close(ready_pipe[0]);
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 13;
        } else {
            char buf = 0;
            ssize_t rn = read(ready_pipe[0], &buf, 1);
            if (rn != 1) {
                fprintf(stderr, "parent: read from ready_pipe failed (rn=%zd, errno=%d:%s)\n", rn, errno, strerror(errno));
                kill(pid, SIGTERM);
                waitpid(pid, NULL, 0);
                close(ready_pipe[0]);
                spm_ip_destroy_shm(&mgr, SHM_NAME);
                return 13;
            }
        }
    }

    /* 收到子进程就绪信号后再进行 notify */
    printf("parent: received child's ready signal, proceeding to notify\n");

    r = spm_ip_mutex_lock(mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_mutex_lock returned %d\n", r);
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        close(ready_pipe[0]);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 5;
    }

    r = spm_ip_condition_notify_all(cond);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_condition_notify_all returned %d\n", r);
        int r2 = spm_ip_mutex_unlock(mutex);
        if (r2 != SPM_IP_SUCCESS) {
            fprintf(stderr, "parent: spm_ip_mutex_unlock returned %d\n", r2);
        }
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        close(ready_pipe[0]);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 6;
    }

    r = spm_ip_mutex_unlock(mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_mutex_unlock returned %d\n", r);
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        close(ready_pipe[0]);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 7;
    }

    /* 关闭读端 */
    close(ready_pipe[0]);

    printf("parent: condition signaled, waiting for child to exit\n");

    /* 等待子进程退出（使用循环与超时保护，避免无限阻塞） */
    int status = 0;
    int waited = 0;
    while (1) {
        pid_t w = waitpid(pid, &status, WNOHANG);
        if (w == pid) {
            break; /* 子进程已退出 */
        } else if (w == 0) {
            /* 子进程仍在运行 */
            if (waited >= 10) { /* 最多等待 10 秒 */
                fprintf(stderr, "parent: child did not exit after %d seconds, killing\n", waited);
                kill(pid, SIGKILL);
                waitpid(pid, &status, 0);
                break;
            }
            sleep(1);
            waited++;
            continue;
        } else {
            /* waitpid 出错 */
            fprintf(stderr, "parent: waitpid failed errno=%d:%s\n", errno, strerror(errno));
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 8;
        }
    }

    /* 检查子进程退出状态 */
    if (WIFEXITED(status)) {
        int exit_code = WEXITSTATUS(status);
        if (exit_code == 0) {
            printf("parent: child exited successfully (code=%d)\n", exit_code);
        } else {
            fprintf(stderr, "parent: child failed with exit code=%d\n", exit_code);
            spm_ip_destroy_shm(&mgr, SHM_NAME);
            return 9;
        }
    } else {
        fprintf(stderr, "parent: child did not exit normally (status=%d)\n", status);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 10;
    }

    /* 清理资源 */
    printf("parent: cleaning up resources\n");
    r = spm_ip_destroy_shm(&mgr, SHM_NAME);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_destroy_shm returned %d\n", r);
        return 11;
    }

    printf("parent: test completed successfully\n");
    return 0;
}

#endif
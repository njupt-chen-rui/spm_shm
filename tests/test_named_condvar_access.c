/*
 * tests/test_named_condvar_access.c
 *
 * 测试命名条件变量在进程间可访问性
 *
 * 测试步骤：
 *  - 父进程创建共享内存并创建命名互斥量与命名条件变量
 *  - 父进程 fork 子进程
 *  - 子进程通过 spm_ip_open_shm + spm_ip_named_*_find 查找命名的互斥量和条件变量
 *  - 子进程在锁住互斥量后向父进程写就绪字节并调用 spm_ip_condition_wait
 *  - 父进程读取就绪字节后调用 spm_ip_condition_notify_all 唤醒子进程
 *  - 子进程被唤醒后解锁并退出，父进程检查退出码判断测试是否成功
 *
 * 该测试验证命名条件变量在不同进程间可通过名称查找并正常等待/唤醒。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#ifdef _WIN32

int main(void) {
    printf("named condition variable cross-process tests are POSIX-only; skipping on Windows\n");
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
    fprintf(stderr, "child: alarm triggered (timeout while waiting on condition)\n");
    _exit(99);
}

static const char* SHM_NAME = "test_named_condvar_shm";
static const char* MUTEX_NAME = "test_named_condvar_mutex";
static const char* COND_NAME = "test_named_condvar_cond";

static int child_process(int ready_fd) {
    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_mutex_t* mutex = NULL;
    spm_ip_condition_t* cond = NULL;
    int r;

    /* 打开共享内存并查找命名对象 */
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

    r = spm_ip_named_condition_find(mgr, COND_NAME, &cond);
    if (r != SPM_IP_SUCCESS || cond == NULL) {
        fprintf(stderr, "child: spm_ip_named_condition_find returned %d\n", r);
        spm_ip_delete_shm_mgr(&mgr);
        return 3;
    }

    printf("child: found named mutex/condition, attempting to lock mutex\n");
    r = spm_ip_mutex_lock(mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "child: spm_ip_mutex_lock returned %d\n", r);
        spm_ip_delete_shm_mgr(&mgr);
        return 4;
    }

    /* 通知父进程已进入等待准备阶段 */
    {
        ssize_t wn = write(ready_fd, "1", 1);
        if (wn != 1) {
            fprintf(stderr, "child: write ready_pipe failed (wn=%zd, errno=%d)\n", wn, errno);
            spm_ip_mutex_unlock(mutex);
            spm_ip_delete_shm_mgr(&mgr);
            return 5;
        }
    }

    printf("child: entering condition_wait\n");
    signal(SIGALRM, child_alarm_handler);
    alarm(10);

    r = spm_ip_condition_wait(cond, mutex);

    alarm(0);
    signal(SIGALRM, SIG_DFL);

    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "child: spm_ip_condition_wait returned %d\n", r);
        spm_ip_mutex_unlock(mutex);
        spm_ip_delete_shm_mgr(&mgr);
        return 6;
    }

    printf("child: awakened, unlocking mutex and exiting\n");
    r = spm_ip_mutex_unlock(mutex);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "child: spm_ip_mutex_unlock returned %d\n", r);
        spm_ip_delete_shm_mgr(&mgr);
        return 7;
    }

    spm_ip_delete_shm_mgr(&mgr);
    close(ready_fd);
    return 0;
}

int main(void) {
    spm_ip_shm_mgr_t* mgr = NULL;
    spm_ip_mutex_t* mutex = NULL;
    spm_ip_condition_t* cond = NULL;
    size_t shm_size = 1024*1024;
    int r;

    printf("parent: creating shared memory '%s'\n", SHM_NAME);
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

    r = spm_ip_named_condition_create(mgr, COND_NAME, &cond);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_named_condition_create returned %d\n", r);
        spm_ip_destroy_shm(&mgr, SHM_NAME);
        return 3;
    }

    int ready_pipe[2] = {-1,-1};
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
        close(ready_pipe[0]);
        int child_result = child_process(ready_pipe[1]);
        close(ready_pipe[1]);
        exit(child_result);
    }

    /* 父进程 */
    close(ready_pipe[1]);
    printf("parent: waiting for child's ready signal\n");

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
        char buf=0;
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

    printf("parent: child ready; locking mutex and notifying\n");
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

    printf("parent: waiting for child to exit\n");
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
    /* Destroy named condition and mutex explicitly before tearing down shared memory (best-effort) */
    r = spm_ip_named_condition_destroy(mgr, COND_NAME);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_named_condition_destroy returned %d (continuing cleanup)\n", r);
    }
    r = spm_ip_named_mutex_destroy(mgr, MUTEX_NAME);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_named_mutex_destroy returned %d (continuing cleanup)\n", r);
    }
    r = spm_ip_destroy_shm(&mgr, SHM_NAME);
    if (r != SPM_IP_SUCCESS) {
        fprintf(stderr, "parent: spm_ip_destroy_shm returned %d\n", r);
        return 13;
    }

    printf("parent: test completed successfully\n");
    return 0;
}

#endif
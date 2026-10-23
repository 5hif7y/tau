#include "core/sched.h"
#include "platform/time.h"
#include "test.h"

#include <poll.h>
#include <stdint.h>
#include <unistd.h>

typedef struct {
	tau_sched *sched;
	int value;
	int *order;
	int *count;
	int stop_at;
} timer_arg;

static void order_cb(void *arg) {
	timer_arg *timer = (timer_arg *)arg;

	timer->order[*timer->count] = timer->value;
	(*timer->count)++;
	if (*timer->count >= timer->stop_at) {
		tau_sched_stop(timer->sched);
	}
}

static void test_timer_order(void) {
	tau_sched sched;
	tau_err err;
	timer_arg args[3];
	int order[3] = {0, 0, 0};
	int count = 0;
	uint64_t now;
	int i;

	TAU_CHECK_INT_EQ(tau_sched_init(&sched, &err), TAU_OK);
	now = tau_now_ms();
	for (i = 0; i < 3; i++) {
		args[i].sched = &sched;
		args[i].order = order;
		args[i].count = &count;
		args[i].stop_at = 3;
		args[i].value = (i + 1) * 10;
	}
	TAU_CHECK_INT_EQ(tau_sched_timer(&sched, now + 30, order_cb, &args[2], NULL, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_sched_timer(&sched, now + 10, order_cb, &args[0], NULL, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_sched_timer(&sched, now + 20, order_cb, &args[1], NULL, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_sched_run(&sched), TAU_OK);
	TAU_CHECK_INT_EQ(count, 3);
	TAU_CHECK_INT_EQ(order[0], 10);
	TAU_CHECK_INT_EQ(order[1], 20);
	TAU_CHECK_INT_EQ(order[2], 30);
	tau_sched_free(&sched);
}

typedef struct {
	tau_sched *sched;
	int value;
	int count;
} cancel_arg;

static void cancel_cb(void *arg) {
	cancel_arg *timer = (cancel_arg *)arg;

	timer->count++;
	tau_sched_stop(timer->sched);
}

static void test_timer_cancel(void) {
	tau_sched sched;
	tau_err err;
	cancel_arg first;
	cancel_arg second;
	uint64_t first_id = 0;
	uint64_t second_id = 0;
	uint64_t now;

	TAU_CHECK_INT_EQ(tau_sched_init(&sched, &err), TAU_OK);
	first.sched = &sched;
	first.value = 1;
	first.count = 0;
	second.sched = &sched;
	second.value = 2;
	second.count = 0;
	now = tau_now_ms();
	TAU_CHECK_INT_EQ(tau_sched_timer(&sched, now + 10, cancel_cb, &first, &first_id, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_sched_timer(&sched, now + 20, cancel_cb, &second, &second_id, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_sched_cancel_timer(&sched, first_id), 1);
	TAU_CHECK_INT_EQ(tau_sched_cancel_timer(&sched, first_id), 0);
	TAU_CHECK_INT_EQ(tau_sched_cancel_timer(&sched, 999999), 0);
	TAU_CHECK_INT_EQ(tau_sched_run(&sched), TAU_OK);
	TAU_CHECK_INT_EQ(first.count, 0);
	TAU_CHECK_INT_EQ(second.count, 1);
	(void)second_id;
	tau_sched_free(&sched);
}

typedef struct {
	tau_sched *sched;
	int value;
	int count;
} post_arg;

static void post_second(void *arg) {
	post_arg *post = (post_arg *)arg;

	post->count++;
	tau_sched_stop(post->sched);
}

static void post_first(void *arg) {
	post_arg *post = (post_arg *)arg;

	post->count++;
	TAU_CHECK_INT_EQ(tau_sched_post(post->sched, post_second, post, NULL), TAU_OK);
}

static void test_post(void) {
	tau_sched sched;
	tau_err err;
	post_arg arg;

	TAU_CHECK_INT_EQ(tau_sched_init(&sched, &err), TAU_OK);
	arg.sched = &sched;
	arg.value = 0;
	arg.count = 0;
	TAU_CHECK_INT_EQ(tau_sched_post(&sched, post_first, &arg, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_sched_run(&sched), TAU_OK);
	TAU_CHECK_INT_EQ(arg.count, 2);
	tau_sched_free(&sched);
}

typedef struct {
	tau_sched *sched;
	int fd;
	int called;
} fd_arg;

static void fd_timer_cb(void *arg) {
	fd_arg *state = (fd_arg *)arg;
	const char byte = 'x';

	TAU_CHECK_INT_EQ((int)write(state->fd, &byte, 1), 1);
}

static void fd_ready_cb(int fd, short revents, void *arg) {
	fd_arg *state = (fd_arg *)arg;
	char byte = 0;

	TAU_CHECK(revents & POLLIN);
	TAU_CHECK_INT_EQ((int)read(fd, &byte, 1), 1);
	TAU_CHECK_INT_EQ(byte, 'x');
	state->called++;
	TAU_CHECK_INT_EQ(tau_sched_unwatch(state->sched, fd), 1);
	tau_sched_stop(state->sched);
}

static void test_fd(void) {
	tau_sched sched;
	tau_err err;
	int fds[2];
	fd_arg arg;

	TAU_CHECK_INT_EQ(pipe(fds), 0);
	TAU_CHECK_INT_EQ(tau_sched_init(&sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_sched_watch(&sched, fds[0], POLLIN, fd_ready_cb, &arg, &err), TAU_OK);
	arg.sched = &sched;
	arg.fd = fds[1];
	arg.called = 0;
	TAU_CHECK_INT_EQ(tau_sched_timer(&sched, tau_now_ms() + 10, fd_timer_cb, &arg, NULL, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_sched_run(&sched), TAU_OK);
	TAU_CHECK_INT_EQ(arg.called, 1);
	TAU_CHECK_INT_EQ(tau_sched_unwatch(&sched, fds[0]), 0);
	tau_sched_free(&sched);
	(void)close(fds[0]);
	(void)close(fds[1]);
}

static void test_no_work(void) {
	tau_sched sched;
	tau_err err;

	TAU_CHECK_INT_EQ(tau_sched_init(&sched, &err), TAU_OK);
	TAU_CHECK_INT_EQ(tau_sched_run(&sched), TAU_ERR_STATE);
	tau_sched_stop(&sched);
	TAU_CHECK_INT_EQ(tau_sched_run(&sched), TAU_OK);
	tau_sched_free(&sched);
}

int main(void) {
	test_timer_order();
	test_timer_cancel();
	test_post();
	test_fd();
	test_no_work();
	TAU_TEST_REPORT("test_sched");
}

#include "core/sched.h"

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "platform/time.h"

typedef struct {
	int fd;
	short events;
	tau_sched_fd_cb cb;
	void *ctx;
	uint64_t generation;
	bool active;
} tau_watch;

typedef struct {
	uint64_t id;
	uint64_t deadline;
	tau_sched_timer_cb cb;
	void *ctx;
	bool canceled;
} tau_timer;

typedef struct {
	tau_sched_post_cb cb;
	void *ctx;
} tau_post;

typedef struct {
	tau_watch *watches;
	size_t watch_len;
	size_t watch_cap;

	tau_timer *timers;
	size_t timer_len;
	size_t timer_cap;

	tau_post *posts;
	size_t post_head;
	size_t post_len;
	size_t post_cap;

	struct pollfd *pollfds;
	size_t *poll_map;
	uint64_t *poll_gen;
	size_t poll_cap;

	uint64_t next_timer_id;
	uint64_t next_generation;
	bool stop;
} tau_sched_impl;

static tau_sched_impl *sched_impl(tau_sched *sched) {
	return sched != NULL ? (tau_sched_impl *)sched->impl : NULL;
}

int tau_sched_init(tau_sched *sched, tau_err *err) {
	tau_sched_impl *impl;

	if (sched == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "sched", "null scheduler");
		return TAU_ERR_INVALID;
	}
	impl = (tau_sched_impl *)calloc(1, sizeof(*impl));
	if (impl == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "sched", "out of memory allocating scheduler");
		return TAU_ERR_NOMEM;
	}
	impl->next_timer_id = 1;
	impl->next_generation = 1;
	sched->impl = impl;
	return TAU_OK;
}

void tau_sched_free(tau_sched *sched) {
	tau_sched_impl *impl = sched_impl(sched);

	if (impl == NULL) {
		return;
	}
	free(impl->watches);
	free(impl->timers);
	free(impl->posts);
	free(impl->pollfds);
	free(impl->poll_map);
	free(impl->poll_gen);
	free(impl);
	sched->impl = NULL;
}

static int watch_reserve(tau_sched_impl *impl, size_t need, tau_err *err) {
	tau_watch *next;
	size_t cap;

	if (need <= impl->watch_cap) {
		return TAU_OK;
	}
	cap = impl->watch_cap != 0 ? impl->watch_cap : 8;
	while (cap < need) {
		if (cap > ((size_t)-1) / 2) {
			tau_err_set(err, TAU_ERR_NOMEM, "sched", "watch table overflow");
			return TAU_ERR_NOMEM;
		}
		cap *= 2;
	}
	next = (tau_watch *)realloc(impl->watches, cap * sizeof(*next));
	if (next == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "sched", "out of memory growing watch table");
		return TAU_ERR_NOMEM;
	}
	impl->watches = next;
	impl->watch_cap = cap;
	return TAU_OK;
}

int tau_sched_watch(tau_sched *sched, int fd, short events, tau_sched_fd_cb cb, void *ctx, tau_err *err) {
	tau_sched_impl *impl = sched_impl(sched);
	size_t i;
	size_t slot = (size_t)-1;

	if (impl == NULL || fd < 0 || cb == NULL || events == 0) {
		tau_err_set(err, TAU_ERR_INVALID, "sched", "invalid watch parameters");
		return TAU_ERR_INVALID;
	}
	for (i = 0; i < impl->watch_len; i++) {
		if (impl->watches[i].active && impl->watches[i].fd == fd) {
			impl->watches[i].events = events;
			impl->watches[i].cb = cb;
			impl->watches[i].ctx = ctx;
			impl->watches[i].generation = impl->next_generation++;
			return TAU_OK;
		}
		if (!impl->watches[i].active && slot == (size_t)-1) {
			slot = i;
		}
	}
	if (slot == (size_t)-1) {
		slot = impl->watch_len;
		if (watch_reserve(impl, slot + 1, err) != TAU_OK) {
			return err != NULL ? err->code : TAU_ERR_NOMEM;
		}
		impl->watch_len++;
	}
	impl->watches[slot].fd = fd;
	impl->watches[slot].events = events;
	impl->watches[slot].cb = cb;
	impl->watches[slot].ctx = ctx;
	impl->watches[slot].generation = impl->next_generation++;
	impl->watches[slot].active = true;
	return TAU_OK;
}

int tau_sched_unwatch(tau_sched *sched, int fd) {
	tau_sched_impl *impl = sched_impl(sched);
	size_t i;

	if (impl == NULL) {
		return 0;
	}
	for (i = 0; i < impl->watch_len; i++) {
		if (impl->watches[i].active && impl->watches[i].fd == fd) {
			impl->watches[i].active = false;
			impl->watches[i].generation = impl->next_generation++;
			return 1;
		}
	}
	return 0;
}

static int timer_reserve(tau_sched_impl *impl, size_t need, tau_err *err) {
	tau_timer *next;
	size_t cap;

	if (need <= impl->timer_cap) {
		return TAU_OK;
	}
	cap = impl->timer_cap != 0 ? impl->timer_cap : 8;
	while (cap < need) {
		if (cap > ((size_t)-1) / 2) {
			tau_err_set(err, TAU_ERR_NOMEM, "sched", "timer heap overflow");
			return TAU_ERR_NOMEM;
		}
		cap *= 2;
	}
	next = (tau_timer *)realloc(impl->timers, cap * sizeof(*next));
	if (next == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "sched", "out of memory growing timer heap");
		return TAU_ERR_NOMEM;
	}
	impl->timers = next;
	impl->timer_cap = cap;
	return TAU_OK;
}

static bool timer_less(const tau_timer *a, const tau_timer *b) {
	if (a->deadline != b->deadline) {
		return a->deadline < b->deadline;
	}
	return a->id < b->id;
}

static void timer_sift_up(tau_sched_impl *impl, size_t index) {
	while (index > 0) {
		size_t parent = (index - 1) / 2;
		tau_timer tmp;

		if (!timer_less(&impl->timers[index], &impl->timers[parent])) {
			break;
		}
		tmp = impl->timers[parent];
		impl->timers[parent] = impl->timers[index];
		impl->timers[index] = tmp;
		index = parent;
	}
}

static void timer_sift_down(tau_sched_impl *impl, size_t index) {
	for (;;) {
		size_t left = (index * 2) + 1;
		size_t right = left + 1;
		size_t smallest = index;
		tau_timer tmp;

		if (left < impl->timer_len && timer_less(&impl->timers[left], &impl->timers[smallest])) {
			smallest = left;
		}
		if (right < impl->timer_len && timer_less(&impl->timers[right], &impl->timers[smallest])) {
			smallest = right;
		}
		if (smallest == index) {
			break;
		}
		tmp = impl->timers[smallest];
		impl->timers[smallest] = impl->timers[index];
		impl->timers[index] = tmp;
		index = smallest;
	}
}

static void timer_pop(tau_sched_impl *impl) {
	if (impl->timer_len == 0) {
		return;
	}
	impl->timer_len--;
	if (impl->timer_len > 0) {
		impl->timers[0] = impl->timers[impl->timer_len];
		timer_sift_down(impl, 0);
	}
}

static void timer_clean_top(tau_sched_impl *impl) {
	while (impl->timer_len > 0 && impl->timers[0].canceled) {
		timer_pop(impl);
	}
}

int tau_sched_timer(tau_sched *sched, uint64_t deadline_ms, tau_sched_timer_cb cb, void *ctx,
					uint64_t *id, tau_err *err) {
	tau_sched_impl *impl = sched_impl(sched);
	tau_timer timer;
	uint64_t timer_id;

	if (impl == NULL || cb == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "sched", "invalid timer parameters");
		return TAU_ERR_INVALID;
	}
	if (timer_reserve(impl, impl->timer_len + 1, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	timer_id = impl->next_timer_id++;
	if (impl->next_timer_id == 0) {
		impl->next_timer_id = 1;
	}
	timer.id = timer_id;
	timer.deadline = deadline_ms;
	timer.cb = cb;
	timer.ctx = ctx;
	timer.canceled = false;
	impl->timers[impl->timer_len] = timer;
	impl->timer_len++;
	timer_sift_up(impl, impl->timer_len - 1);
	if (id != NULL) {
		*id = timer_id;
	}
	return TAU_OK;
}

int tau_sched_cancel_timer(tau_sched *sched, uint64_t id) {
	tau_sched_impl *impl = sched_impl(sched);
	size_t i;

	if (impl == NULL) {
		return 0;
	}
	for (i = 0; i < impl->timer_len; i++) {
		if (impl->timers[i].id == id && !impl->timers[i].canceled) {
			impl->timers[i].canceled = true;
			return 1;
		}
	}
	return 0;
}

static int post_reserve(tau_sched_impl *impl, size_t need, tau_err *err) {
	tau_post *next;
	size_t cap;

	if (need <= impl->post_cap) {
		return TAU_OK;
	}
	cap = impl->post_cap != 0 ? impl->post_cap : 8;
	while (cap < need) {
		if (cap > ((size_t)-1) / 2) {
			tau_err_set(err, TAU_ERR_NOMEM, "sched", "post queue overflow");
			return TAU_ERR_NOMEM;
		}
		cap *= 2;
	}
	next = (tau_post *)realloc(impl->posts, cap * sizeof(*next));
	if (next == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "sched", "out of memory growing post queue");
		return TAU_ERR_NOMEM;
	}
	impl->posts = next;
	impl->post_cap = cap;
	return TAU_OK;
}

int tau_sched_post(tau_sched *sched, tau_sched_post_cb cb, void *ctx, tau_err *err) {
	tau_sched_impl *impl = sched_impl(sched);

	if (impl == NULL || cb == NULL) {
		tau_err_set(err, TAU_ERR_INVALID, "sched", "invalid post parameters");
		return TAU_ERR_INVALID;
	}
	if (impl->post_head == impl->post_len) {
		impl->post_head = 0;
		impl->post_len = 0;
	}
	if (post_reserve(impl, impl->post_len + 1, err) != TAU_OK) {
		return err != NULL ? err->code : TAU_ERR_NOMEM;
	}
	impl->posts[impl->post_len].cb = cb;
	impl->posts[impl->post_len].ctx = ctx;
	impl->post_len++;
	return TAU_OK;
}

static void run_posts(tau_sched_impl *impl) {
	while (impl->post_head < impl->post_len && !impl->stop) {
		tau_sched_post_cb cb = impl->posts[impl->post_head].cb;
		void *ctx = impl->posts[impl->post_head].ctx;

		impl->post_head++;
		cb(ctx);
		if (impl->post_head == impl->post_len) {
			impl->post_head = 0;
			impl->post_len = 0;
		}
	}
}

static void run_timers(tau_sched_impl *impl) {
	uint64_t now;

	for (;;) {
		timer_clean_top(impl);
		if (impl->timer_len == 0 || impl->stop) {
			return;
		}
		now = tau_now_ms();
		if (impl->timers[0].deadline > now) {
			return;
		}
		{
			tau_sched_timer_cb cb = impl->timers[0].cb;
			void *ctx = impl->timers[0].ctx;

			timer_pop(impl);
			cb(ctx);
		}
	}
}

static int poll_reserve(tau_sched_impl *impl, size_t need, tau_err *err) {
	struct pollfd *pfds;
	size_t *map;
	uint64_t *gen;
	size_t cap;

	if (need <= impl->poll_cap) {
		return TAU_OK;
	}
	cap = impl->poll_cap != 0 ? impl->poll_cap : 8;
	while (cap < need) {
		if (cap > ((size_t)-1) / 2) {
			tau_err_set(err, TAU_ERR_NOMEM, "sched", "poll table overflow");
			return TAU_ERR_NOMEM;
		}
		cap *= 2;
	}
	pfds = (struct pollfd *)realloc(impl->pollfds, cap * sizeof(*pfds));
	if (pfds == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "sched", "out of memory growing poll table");
		return TAU_ERR_NOMEM;
	}
	impl->pollfds = pfds;
	map = (size_t *)realloc(impl->poll_map, cap * sizeof(*map));
	if (map == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "sched", "out of memory growing poll map");
		return TAU_ERR_NOMEM;
	}
	impl->poll_map = map;
	gen = (uint64_t *)realloc(impl->poll_gen, cap * sizeof(*gen));
	if (gen == NULL) {
		tau_err_set(err, TAU_ERR_NOMEM, "sched", "out of memory growing poll generation table");
		return TAU_ERR_NOMEM;
	}
	impl->poll_gen = gen;
	impl->poll_cap = cap;
	return TAU_OK;
}

int tau_sched_run(tau_sched *sched) {
	tau_sched_impl *impl = sched_impl(sched);

	if (impl == NULL) {
		return TAU_ERR_INVALID;
	}
	while (!impl->stop) {
		size_t nfds = 0;
		size_t i;
		int timeout;
		int rc;

		run_posts(impl);
		if (impl->stop) {
			break;
		}
		run_timers(impl);
		if (impl->stop) {
			break;
		}
		for (i = 0; i < impl->watch_len; i++) {
			if (impl->watches[i].active) {
				nfds++;
			}
		}
		if (nfds != 0) {
			if (poll_reserve(impl, nfds, NULL) != TAU_OK) {
				return TAU_ERR_NOMEM;
			}
		}
		nfds = 0;
		for (i = 0; i < impl->watch_len; i++) {
			if (!impl->watches[i].active) {
				continue;
			}
			impl->pollfds[nfds].fd = impl->watches[i].fd;
			impl->pollfds[nfds].events = impl->watches[i].events;
			impl->pollfds[nfds].revents = 0;
			impl->poll_map[nfds] = i;
			impl->poll_gen[nfds] = impl->watches[i].generation;
			nfds++;
		}
		timer_clean_top(impl);
		if (impl->post_head < impl->post_len) {
			timeout = 0;
		} else if (impl->timer_len != 0) {
			uint64_t now = tau_now_ms();
			uint64_t deadline = impl->timers[0].deadline;
			if (deadline <= now) {
				timeout = 0;
			} else if (deadline - now > (uint64_t)INT_MAX) {
				timeout = INT_MAX;
			} else {
				timeout = (int)(deadline - now);
			}
		} else if (nfds == 0) {
			return TAU_ERR_STATE;
		} else {
			timeout = -1;
		}
		rc = poll(impl->pollfds, (nfds_t)nfds, timeout);
		if (rc < 0) {
			if (errno == EINTR) {
				continue;
			}
			return TAU_ERR_IO;
		}
		for (i = 0; i < nfds && !impl->stop; i++) {
			size_t index = impl->poll_map[i];
			tau_watch *watch;

			if (impl->pollfds[i].revents == 0) {
				continue;
			}
			watch = &impl->watches[index];
			if (!watch->active || watch->generation != impl->poll_gen[i] ||
				watch->fd != impl->pollfds[i].fd) {
				continue;
			}
			watch->cb(watch->fd, impl->pollfds[i].revents, watch->ctx);
		}
	}
	return TAU_OK;
}

void tau_sched_stop(tau_sched *sched) {
	tau_sched_impl *impl = sched_impl(sched);

	if (impl != NULL) {
		impl->stop = true;
	}
}

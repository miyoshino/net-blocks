#include "nb_runtime.h"
#include "rpc_test.h"
#include <stdio.h>
#include <stdint.h>

#define TOTAL_CALLS (1000)
#define PARALLEL (8)
// Upper bound on main loop iterations before the test is declared stuck
#define MAX_STEPS (10000000)

static nb__connection_t* conn;
static int issued = 0;
static int completed = 0;
static int failures = 0;
static int in_flight = 0;

static void fail(const char* msg, int seq) {
	fprintf(stderr, "FAIL: %s (seq %d)\n", msg, seq);
	failures++;
}

// user carries the sequence number the request was sent with, the response
// must echo the same number back
static void on_echo(void* user, char* resp, int len, int status) {
	int seq = (int)(intptr_t)user;
	in_flight--;
	completed++;
	if (status != NB_RPC_OK) {
		fail("echo returned an error status", seq);
		return;
	}
	int got;
	if (len != sizeof(got)) {
		fail("echo response has the wrong length", seq);
		return;
	}
	memcpy(&got, resp, sizeof(got));
	if (got != seq)
		fail("response matched to the wrong call", seq);
}

static int expected_status;
static int status_done;
static void on_status(void* user, char* resp, int len, int status) {
	status_done = 1;
	if (status != expected_status)
		fail("unexpected status", status);
	if (resp != NULL || len != 0)
		fail("error response carries a payload", status);
}

static int stop_done;
static void on_stop(void* user, char* resp, int len, int status) {
	stop_done = 1;
}

static void issue_one(void) {
	int seq = issued;
	// Alternate between responses from inside the handler and deferred ones
	unsigned int method = (seq % 2) ? METHOD_DEFERRED_ECHO : METHOD_ECHO;
	int r = nb__rpc_call(conn, method, (char*)&seq, sizeof(seq), on_echo, (void*)(intptr_t)seq);
	if (r < 0) {
		fail("call rejected", seq);
		return;
	}
	issued++;
	in_flight++;
}

static void callback(int event, nb__connection_t* c) {
}

static int run_until(int* flag) {
	for (int i = 0; i < MAX_STEPS && !*flag; i++)
		nb__main_loop_step();
	return *flag;
}

static void expect_status(unsigned int method, int status, const char* what) {
	expected_status = status;
	status_done = 0;
	if (nb__rpc_call(conn, method, NULL, 0, on_status, NULL) < 0 || !run_until(&status_done))
		fail(what, -1);
}

// Usage: client                       default ids, stops the server at the end
//        client <host> <app> <stop>     own ids, stops the server only if <stop> is 1
int main(int argc, char* argv[]) {
	const char* host = CLIENT_ID;
	unsigned int app = CLIENT_APP;
	int stop_server = 1;
	if (argc >= 4) {
		host = argv[1];
		app = atoi(argv[2]);
		stop_server = atoi(argv[3]);
	}

	nb__ipc_init("/tmp/ipc_socket", 0);
	nb__my_host_id = inet_addr(host);
	nb__net_init();

	conn = nb__establish(inet_addr(SERVER_ID), SERVER_APP, app, callback);

	// Keep PARALLEL calls in flight until TOTAL_CALLS have completed
	int steps = 0;
	while (completed < TOTAL_CALLS && steps < MAX_STEPS) {
		while (in_flight < PARALLEL && issued < TOTAL_CALLS)
			issue_one();
		nb__main_loop_step();
		steps++;
	}
	if (completed != TOTAL_CALLS)
		fail("not all calls completed", completed);

	expect_status(METHOD_UNKNOWN, NB_RPC_NO_METHOD, "unknown method did not report NO_METHOD");
	expect_status(METHOD_FAIL, NB_RPC_APP_ERROR, "failing handler did not report APP_ERROR");

	if (stop_server) {
		nb__rpc_call(conn, METHOD_STOP, NULL, 0, on_stop, NULL);
		run_until(&stop_done);
	}

	nb__destablish(conn);
	if (failures == 0) {
		printf("PASS [%s:%u]: %d calls, %d in parallel\n", host, app, completed, PARALLEL);
		return 0;
	}
	printf("FAILED: %d failures\n", failures);
	return 1;
}

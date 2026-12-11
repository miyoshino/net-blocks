#include "nb_runtime.h"
#include "rpc_test.h"
#include <stdio.h>

static int running = 1;

// Requests answered later from the main loop, as a handler waiting on a
// downstream call would. Only (c, req_id) and a copy of the request are kept:
// the request pointer is valid only inside the handler.
#define MAX_DEFERRED (64)
struct deferred {
	nb__connection_t* c;
	unsigned int req_id;
	char data[64];
	int len;
};
static struct deferred deferred[MAX_DEFERRED];
static int num_deferred = 0;

static void handle_echo(nb__connection_t* c, unsigned int req_id, char* req, int len) {
	nb__rpc_respond(c, req_id, req, len);
}

static void handle_deferred_echo(nb__connection_t* c, unsigned int req_id, char* req, int len) {
	nb__assert(num_deferred < MAX_DEFERRED && len <= 64, "Too many deferred requests");
	struct deferred* d = &deferred[num_deferred++];
	d->c = c;
	d->req_id = req_id;
	memcpy(d->data, req, len);
	d->len = len;
}

static void handle_fail(nb__connection_t* c, unsigned int req_id, char* req, int len) {
	nb__rpc_respond_error(c, req_id, NB_RPC_APP_ERROR);
}

static void handle_stop(nb__connection_t* c, unsigned int req_id, char* req, int len) {
	nb__rpc_respond(c, req_id, req, len);
	running = 0;
}

static void callback(int event, nb__connection_t* c) {
}

int main(int argc, char* argv[]) {
	nb__ipc_init("/tmp/ipc_socket", 1);
	nb__my_host_id = inet_addr(SERVER_ID);
	nb__net_init();

	nb__rpc_register(METHOD_ECHO, handle_echo);
	nb__rpc_register(METHOD_DEFERRED_ECHO, handle_deferred_echo);
	nb__rpc_register(METHOD_FAIL, handle_fail);
	nb__rpc_register(METHOD_STOP, handle_stop);

	nb__connection_t* conn = nb__establish(inet_addr(CLIENT_ID), CLIENT_APP, SERVER_APP, callback);

	while (running) {
		nb__main_loop_step();
		// Answer deferred requests in reverse order, so responses also arrive
		// out of request order at the client
		while (num_deferred > 0) {
			struct deferred* d = &deferred[--num_deferred];
			nb__rpc_respond(d->c, d->req_id, d->data, d->len);
		}
	}
	// Let the last response leave before tearing down
	for (int i = 0; i < 100; i++)
		nb__main_loop_step();
	nb__destablish(conn);
	printf("Server done\n");
	return 0;
}

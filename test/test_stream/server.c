#include "nb_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

// Reads the stream with a deliberately small, odd-sized buffer so reads cross
// segment boundaries, and checks every byte.

char client_id[] = "1.0.0.2";
char server_id[] = "1.0.0.1";

static int expected_total;
static int received = 0;
static int errors = 0;
static int done = 0;

static void callback(int event, nb__connection_t* c) {
	if (event == QUEUE_EVENT_READ_READY) {
		char buff[333];
		int len;
		while ((len = nb__read(c, buff, sizeof(buff))) > 0) {
			for (int i = 0; i < len; i++) {
				if (buff[i] != (char)((received + i) * 7 + 3))
					errors++;
			}
			received += len;
		}
		if (received >= expected_total && !done) {
			char reply[64];
			int n = sprintf(reply, "received=%d errors=%d", received, errors);
			nb__send(c, reply, n);
			printf("Server: %s\n", reply);
			done = 1;
		}
	}
}

int main(int argc, char* argv[]) {
	expected_total = argc > 1 ? atoi(argv[1]) : 100000;
	nb__ipc_init("/tmp/ipc_socket_stream", 1);
	nb__my_host_id = inet_addr(server_id);
	nb__net_init();

	nb__connection_t* conn = nb__establish(inet_addr(client_id), 8081, 8080, callback);
	int linger = 0;
	for (int count = 0; count < 4000000 && linger < 200000; count++) {
		nb__main_loop_step();
		if (done) linger++;
		if (count % 100 == 0) usleep(10);
	}
	nb__destablish(conn);
	nb__ipc_deinit();
	return (done && errors == 0) ? 0 : 1;
}

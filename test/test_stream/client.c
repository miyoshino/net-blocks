#include "nb_runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

// Sends one large buffer (much larger than one packet) and waits for the
// server to echo back the number of bytes it received and verified.

char client_id[] = "1.0.0.2";
char server_id[] = "1.0.0.1";

static int running = 1;
static void callback(int event, nb__connection_t* c) {
	if (event == QUEUE_EVENT_READ_READY) {
		char buff[64];
		int len = nb__read(c, buff, sizeof(buff) - 1);
		buff[len] = 0;
		printf("Server reply = %s\n", buff);
		running = 0;
	}
}

int main(int argc, char* argv[]) {
	int total = argc > 1 ? atoi(argv[1]) : 100000;
	nb__ipc_init("/tmp/ipc_socket_stream", 0);
	nb__my_host_id = inet_addr(client_id);
	nb__net_init();

	nb__connection_t* conn = nb__establish(inet_addr(server_id), 8080, 8081, callback);

	char* data = malloc(total);
	for (int i = 0; i < total; i++)
		data[i] = (char)(i * 7 + 3);

	int sent = nb__send_all(conn, data, total);
	printf("Sent %d / %d bytes\n", sent, total);

	for (int count = 0; running && count < 2000000; count++) {
		nb__main_loop_step();
		if (count % 100 == 0) usleep(10);
	}
	nb__destablish(conn);
	nb__ipc_deinit();
	free(data);
	return running ? 1 : 0;
}

#include "nb_runtime.h"
#include <stdio.h>
#include <unistd.h>
#include <time.h>

#define CLIENT_MSG ("Hello from client")

char client_id[] = "1.0.0.2";
char server_id[] = "1.0.0.1";


int running = 1;
static int message_ok = 0;
static void callback(int event, nb__connection_t * c) {
	if (event == QUEUE_EVENT_READ_READY) {
		char buff[65];
		int len = nb__read(c, buff, 64);
		buff[len] = 0;	

		printf("Received = %s\n", buff);
        message_ok = len == sizeof("Hello from server")
            && memcmp(buff, "Hello from server", sizeof("Hello from server")) == 0;	

		running = 0;
	}
}

int main(int argc, char* argv[]) {
    setvbuf(stdout, NULL, _IOLBF, 0);
	nb__dpdk_init(argc, argv);
	printf("DPDK initialized\n");

	unsigned int server_id_i = inet_addr(server_id);
	unsigned int client_id_i = inet_addr(client_id);

	nb__my_host_id = client_id_i;

	nb__net_init();


	nb__connection_t * conn = nb__establish(server_id_i, 8080, 8081, callback);
	
	nb__send(conn, CLIENT_MSG, sizeof(CLIENT_MSG));

    struct timespec start, now;
    clock_gettime(CLOCK_MONOTONIC, &start);
    const int record_only = getenv("NB_DPDK_RECORD_ONLY") != NULL;
	while (running) {
        clock_gettime(CLOCK_MONOTONIC, &now);
        double elapsed = now.tv_sec - start.tv_sec
            + (now.tv_nsec - start.tv_nsec) / 1e9;
        if (elapsed >= (record_only ? 0.5 : 5.0))
            break;
		nb__main_loop_step();
		usleep(100 * 1000);
	}
	nb__destablish(conn);
    nb__dpdk_deinit();
    if (record_only) {
        printf("Recording complete (not a receive test)\n");
        return 0;
    }
    if (!message_ok)
        fprintf(stderr, "FAIL: expected message was not received\n");
    return message_ok ? 0 : 1;
	
}

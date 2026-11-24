#include "nb_runtime.h"
#include <stdio.h>
#include <unistd.h>
#include <time.h>

#define CLIENT_MSG ("Hello from client")

int main(int argc, char* argv[]){
    int packet_size = 0;
    nb__dpdk_init(argc, argv);
    printf("DPDK initialized\n");

    int received = 0;
    struct timespec start, now;
    clock_gettime(CLOCK_MONOTONIC, &start);

    while(received < 3){
        // check time out 
        clock_gettime(CLOCK_MONOTONIC, &now);
        double elapsed = (double)(now.tv_sec - start.tv_sec)
            + (double)(now.tv_nsec - start.tv_nsec) / 1000000000.0;
        if (elapsed >= 5.0) {
            fprintf(stderr, "Timed out: received %d/3 packets\n", received);
            break;
        }

        const int headroom = 32;
        char* buf = nb__poll_packet(&packet_size, headroom);
        
        if (buf != NULL){
            const unsigned char* data = (const unsigned char*)(buf + headroom);
            printf("Packet %d: %d bytes\n", received + 1, packet_size);
            for (int i = 0; i < packet_size; i++){
                printf("%02X ",(unsigned int)data[i]);
            }
            printf("\n");
            /* Send only the packet bytes, excluding NetBlocks headroom. */
            char *send_buf = nb__request_send_buffer();
            if (send_buf == NULL) {
                fprintf(stderr, "Failed to allocate send buffer\n");
                free(buf);
                nb__dpdk_deinit();
                return 1;
            }

            /* 今回は64バイトの既知の入力を使う */
            memcpy(send_buf + nb__packet_headroom,
                buf + headroom, packet_size);

            int sent = nb__send_packet(
                send_buf + nb__packet_headroom, packet_size);

            /* 成功・失敗にかかわらず、テストが所有するバッファを返却 */
            nb__return_send_buffer(send_buf);

            if (sent != packet_size) {
                fprintf(stderr, "Failed to send packet\n");
                free(buf);
                nb__dpdk_deinit();
                return 1;
            }
            free(buf);
            received++;
        }
    }
    
    nb__dpdk_deinit();
    return received == 3 ? 0 : 1;
}

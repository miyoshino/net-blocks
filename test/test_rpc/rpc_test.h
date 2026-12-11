#ifndef RPC_TEST_H
#define RPC_TEST_H

#define CLIENT_ID "1.0.0.2"
#define SERVER_ID "1.0.0.1"
#define SERVER_APP (8080)
#define CLIENT_APP (8081)

// Responds from inside the handler with the request bytes
#define METHOD_ECHO (1)
// Keeps (c, req_id) and responds with the request bytes from the main loop
#define METHOD_DEFERRED_ECHO (2)
// Responds with NB_RPC_APP_ERROR
#define METHOD_FAIL (3)
// Responds, then the server exits
#define METHOD_STOP (4)
// Never registered on the server
#define METHOD_UNKNOWN (77)

#endif

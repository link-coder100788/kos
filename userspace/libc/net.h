#ifndef C_NET_H
#define C_NET_H

#include "__kos_c.h"
__KOS_BEGIN_C

// The network: HTTP and HTTPS requests, ping, plain TCP connections and
// UDP sockets.
// Host names are looked up for you. Everything here waits until it's
// done (or has failed, after about 15 seconds); on failure it returns -1
// or NULL, and last_error() (sys.h) says why.

__KOS_END_C
#include <stddef.h>
__KOS_BEGIN_C
__KOS_END_C
#include <stdint.h>
__KOS_BEGIN_C

// ---- HTTP ----------------------------------------------------------------------
// Redirects are followed. HTTPS is encrypted but the server's certificate
// isn't checked yet. Bodies are cut off at 4 MiB.

typedef struct {
    int status;       // 200, 404, ...
    char* body;       // body_len bytes, with a NUL after them
    size_t body_len;
    char* headers;    // "Name: value\n" lines
} http_response_t;

// The fields of a request; a NULL method is GET, NULL headers none.
// headers holds extra "Name: value" lines, separated by \n.
typedef struct {
    const char* method;
    const char* url;
    const char* headers;
    const void* body;
    size_t body_len;
} http_request_t;

// Makes the request (http:// or https:// URL) and waits for the whole
// response. Returns it (http_free it when done), or NULL if there was no
// response at all; an error status like 404 is still a response.
http_response_t* http_request(const http_request_t* request) __KOS_NOTHROW;
// http_request with method GET and no headers or body.
http_response_t* http_get(const char* url) __KOS_NOTHROW;
// A POST with a body of the given Content-Type (e.g. "application/json").
http_response_t* http_post(const char* url, const char* content_type, const void* body, size_t len) __KOS_NOTHROW;

// Copies header `name`'s value (case doesn't matter) into buf, NUL-
// terminated. Returns 1, or 0 if the response doesn't have it.
int http_header(const http_response_t* response, const char* name, char* buf, size_t max) __KOS_NOTHROW;

// Frees a response and everything in it. http_free(NULL) does nothing.
void http_free(http_response_t* response) __KOS_NOTHROW;

// ---- other things ------------------------------------------------------------------

// Pings host (a name or an IPv4 address). Returns the round trip in ms.
long ping(const char* host) __KOS_NOTHROW;

// This machine's IPv4 address ("10.0.2.15"), NUL-terminated. Returns its
// length, or -1 before the network is set up.
long net_address(char* buf, size_t max) __KOS_NOTHROW;

// ---- TCP ---------------------------------------------------------------------------
// A connection is a number. It's closed when the program ends, if it
// hasn't closed it itself.

// Connects to host:port. Returns the connection, or -1.
long tcp_connect(const char* host, int port) __KOS_NOTHROW;

// Sends len bytes. Returns len, or -1 (the connection was closed or
// reset, say).
long tcp_send(long conn, const void* data, size_t len) __KOS_NOTHROW;
// Sends a NUL-terminated string (without the NUL). As tcp_send.
long tcp_send_str(long conn, const char* s) __KOS_NOTHROW;

// Waits for data and reads up to max bytes. Returns how many, 0 once the
// other side has closed the connection (and everything's been read), or -1.
long tcp_recv(long conn, void* buf, size_t max) __KOS_NOTHROW;

// Like tcp_recv, but doesn't wait: returns TCP_NOTHING_YET if nothing has
// arrived. For programs that also have a window to keep drawing.
#define TCP_NOTHING_YET (-2)
long tcp_try_recv(long conn, void* buf, size_t max) __KOS_NOTHROW;

// Reads one line (up to \n, which isn't kept; a \r before it is dropped
// too) into buf, NUL-terminated. Returns its length, or -1 if the
// connection closed first. Lines longer than max - 1 are cut short.
long tcp_recv_line(long conn, char* buf, size_t max) __KOS_NOTHROW;

// Closes the connection (the other side then reads its end), and frees
// its number.
void tcp_close(long conn) __KOS_NOTHROW;

// ---- TCP listening --------------------------------------------------------------
// A listener is a number too, waiting for connections on one local port.
// Each connection it accepts is an ordinary connection for the tcp_*
// calls above. A listener is closed when the program ends, if it hasn't
// closed it itself.

// Who an accepted connection is from.
typedef struct {
    char host[16];    // "10.0.2.2"
    int port;
} tcp_peer_t;

// Listens on local port. Returns the listener, or -1 (if the port is
// already being listened on, say).
long tcp_listen(int port) __KOS_NOTHROW;

// Waits for a connection. Returns it, or -1. from may be NULL.
long tcp_accept(long listener, tcp_peer_t* from) __KOS_NOTHROW;

// Like tcp_accept, but doesn't wait: returns TCP_NOTHING_YET if no
// connection has come in.
long tcp_try_accept(long listener, tcp_peer_t* from) __KOS_NOTHROW;

// Stops listening; connections that came in but weren't accepted are closed.
void tcp_listen_close(long listener) __KOS_NOTHROW;

// ---- UDP ---------------------------------------------------------------------------
// A socket is a number, bound to one local port. Each send is one datagram
// of at most UDP_MAX_DATAGRAM bytes; datagrams can be lost or arrive out
// of order, as UDP allows. Up to 64 received datagrams wait to be read
// (more are dropped). A socket is closed when the program ends, if it
// hasn't closed it itself.

#define UDP_MAX_DATAGRAM 1472

// Where a datagram came from.
typedef tcp_peer_t udp_from_t;

// Opens a socket on local port (0 picks a free one). Returns it, or -1.
long udp_open(int port) __KOS_NOTHROW;

// Sends len bytes as one datagram to host:port. Returns 0, or -1.
long udp_send(long sock, const char* host, int port, const void* data, size_t len) __KOS_NOTHROW;
// Sends a NUL-terminated string (without the NUL) as one datagram.
long udp_send_str(long sock, const char* host, int port, const char* s) __KOS_NOTHROW;

// Waits for a datagram and reads it into buf, cut short at max bytes.
// Returns its length (which can be 0), or -1. from may be NULL.
long udp_recv(long sock, void* buf, size_t max, udp_from_t* from) __KOS_NOTHROW;

// Like udp_recv, but doesn't wait: returns UDP_NOTHING_YET if nothing has
// arrived.
#define UDP_NOTHING_YET (-2)
long udp_try_recv(long sock, void* buf, size_t max, udp_from_t* from) __KOS_NOTHROW;

// Closes the socket, freeing its port; datagrams waiting are dropped.
void udp_close(long sock) __KOS_NOTHROW;

__KOS_END_C
#endif //C_NET_H

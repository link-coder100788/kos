// sshd: an SSH 2 server, so another computer can log in to KOS.
//
//   bg sshd [-p port]   serve on port (22 if not given) in the background
//
// Run it as root (`su`, then `bg sshd`): it logs people in with their KOS
// account's name and password, and runs their session as them. Logging
// out of KOS leaves it running. Under QEMU, forward a port to it:
// `make run-gui FWD="tcp::2222-:22"`, then `ssh -p 2222 alice@localhost`
// on this computer. The host key is made the first time, in
// /.kos/ssh/sshd_host_key, which only root can read. A background
// program's output is thrown away, so sshd notes what it does in
// /.kos/ssh/sshd.log.
//
// One set of algorithms, the same as ssh's and offered by every OpenSSH
// client: key exchange curve25519-sha256, host key ssh-ed25519, cipher
// aes256-gcm@openssh.com.
//
// Each connection gets a copy of sshd of its own (fork), so several people
// can be logged in at once. A session runs /bin/sh as the user, in their
// home folder: with a terminal (what `ssh host` asks for) on a
// pseudo-terminal, so line editing, Ctrl+C and programs that take the
// keyboard raw (iex, lua) work as on the console; without one (`ssh host
// command`), with its stdin, stdout and stderr on pipes. `ssh host command`
// runs `sh -c command`. Hanging up ends the session's programs (SIGHUP).

#include "../libc/sys.h"
#include "../libc/net.h"
#include "../libc/crypto.h"
#include "../libc/stdio.h"
#include "../libc/stdlib.h"
#include "../libc/string.h"
#include "../libc/time.h"
#include "../libc/unistd.h"
#include "../libc/poll.h"
#include "../libc/pty.h"
#include "../libc/signal.h"
#include "../libc/errno.h"
#include "../libc/sys/wait.h"
#include "../libc/sys/socket.h"
#include "../libc/netinet/in.h"
#include "../libc/arpa/inet.h"
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>

#define SSH_DIR "/.kos/ssh"
#define HOST_KEY SSH_DIR "/sshd_host_key"
#define LOG_FILE SSH_DIR "/sshd.log"
/// The log starts again once it's bigger than this.
#define LOG_MAX (256 * 1024)
#define VERSION "SSH-2.0-KOS_sshd_1.0"
#define DEFAULT_PORT 22
/// The biggest packet we take (RFC 4253 says at least 35000).
#define MAX_PACKET 65536
/// Our receive window, and the most data per packet we ask for.
#define WINDOW (1024 * 1024)
#define MAX_DATA 32768
/// How long a client gets to log in, and how many tries.
#define LOGIN_MS 60000
#define PASSWORD_TRIES 3
#define EXEC_MAX 4096

// Message numbers (RFC 4250).
enum {
    MSG_DISCONNECT = 1, MSG_IGNORE = 2, MSG_UNIMPLEMENTED = 3, MSG_DEBUG = 4,
    MSG_SERVICE_REQUEST = 5, MSG_SERVICE_ACCEPT = 6,
    MSG_KEXINIT = 20, MSG_NEWKEYS = 21, MSG_KEX_ECDH_INIT = 30, MSG_KEX_ECDH_REPLY = 31,
    MSG_USERAUTH_REQUEST = 50, MSG_USERAUTH_FAILURE = 51, MSG_USERAUTH_SUCCESS = 52,
    MSG_GLOBAL_REQUEST = 80, MSG_REQUEST_SUCCESS = 81, MSG_REQUEST_FAILURE = 82,
    MSG_CHANNEL_OPEN = 90, MSG_CHANNEL_OPEN_CONFIRMATION = 91, MSG_CHANNEL_OPEN_FAILURE = 92,
    MSG_CHANNEL_WINDOW_ADJUST = 93, MSG_CHANNEL_DATA = 94, MSG_CHANNEL_EXTENDED_DATA = 95,
    MSG_CHANNEL_EOF = 96, MSG_CHANNEL_CLOSE = 97, MSG_CHANNEL_REQUEST = 98,
    MSG_CHANNEL_SUCCESS = 99, MSG_CHANNEL_FAILURE = 100,
};

/// DISCONNECT reasons (RFC 4253 11.1).
enum { DISCONNECT_PROTOCOL_ERROR = 2, DISCONNECT_KEY_EXCHANGE_FAILED = 3, DISCONNECT_BY_APPLICATION = 11,
       DISCONNECT_NO_MORE_AUTH_METHODS = 14 };

// ---- the log -------------------------------------------------------------------------

static void log_line(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

static void log_line(const char* fmt, ...) {
    char line[512];
    time_t now = time(NULL);
    struct tm tm;
    size_t n = now > 0 ? strftime(line, sizeof line, "%Y-%m-%d %H:%M:%S ", localtime_r(&now, &tm)) : 0;
    va_list args;
    va_start(args, fmt);
    vsnprintf(line + n, sizeof line - n - 1, fmt, args);
    va_end(args);
    strcat(line, "\n");
    // Shown when started with `run`; `bg` throws it away.
    write_str(line);
    // The log is root's, whoever's logged in.
    long uid = getuid();
    set_uid(0);
    if (fs_size(LOG_FILE) > LOG_MAX) fs_remove(LOG_FILE);
    fs_append(LOG_FILE, line, strlen(line));
    set_uid(uid);
}

// ---- ending ---------------------------------------------------------------------------

/// This copy of sshd serves a connection (it isn't the one accepting them).
static bool in_session;
/// Who's connected, for the log.
static char client[32];
/// The session's shell, once it's started (it leads its own process group).
static pid_t shell_pid;

/// Ends the session (or, outside one, sshd), noting why. Whatever the
/// session left running is hung up on.
__attribute__((noreturn)) static void fail(const char* why) {
    if (!in_session) {
        log_line("sshd: %s", why);
        exit(0);
    }
    log_line("%s: %s", client, why);
    if (shell_pid > 0) kill(-shell_pid, SIGHUP);
    exit(0);
}

// ---- base64 --------------------------------------------------------------------------

/// Writes data as base64 (with padding) into out, NUL-terminated. out needs
/// 4 * ((len + 2) / 3) + 1 bytes.
static void base64(char* out, const uint8_t* data, size_t len) {
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = data[i] << 16;
        if (i + 1 < len) v |= data[i + 1] << 8;
        if (i + 2 < len) v |= data[i + 2];
        out[o++] = digits[v >> 18];
        out[o++] = digits[(v >> 12) & 63];
        out[o++] = i + 1 < len ? digits[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < len ? digits[v & 63] : '=';
    }
    out[o] = '\0';
}

// ---- building and reading messages (as in ssh.c) -------------------------------------------

typedef struct {
    uint8_t* data;
    size_t len;
    size_t cap;
} buf_t;

static void buf_reserve(buf_t* b, size_t more) {
    if (b->len + more <= b->cap) return;
    size_t cap = b->cap ? b->cap * 2 : 256;
    while (cap < b->len + more) cap *= 2;
    uint8_t* data = alloc(cap);
    if (!data) fail("out of memory");
    if (b->data) {
        memcpy(data, b->data, b->len);
        free(b->data);
    }
    b->data = data;
    b->cap = cap;
}

static void buf_free(buf_t* b) {
    free(b->data);
    *b = (buf_t){0};
}

static void put_bytes(buf_t* b, const void* data, size_t len) {
    buf_reserve(b, len);
    memcpy(b->data + b->len, data, len);
    b->len += len;
}

static void put_u8(buf_t* b, uint8_t v) {
    put_bytes(b, &v, 1);
}

static void put_u32(buf_t* b, uint32_t v) {
    uint8_t be[4] = {v >> 24, v >> 16, v >> 8, v};
    put_bytes(b, be, 4);
}

static void put_string(buf_t* b, const void* data, size_t len) {
    put_u32(b, (uint32_t)len);
    put_bytes(b, data, len);
}

static void put_cstr(buf_t* b, const char* s) {
    put_string(b, s, strlen(s));
}

/// An unsigned big-endian number as an mpint: no leading zeros, and a zero
/// byte in front if the top bit is set.
static void put_mpint(buf_t* b, const uint8_t* num, size_t len) {
    while (len > 0 && num[0] == 0) {
        num++;
        len--;
    }
    bool pad = len > 0 && (num[0] & 0x80);
    put_u32(b, (uint32_t)(len + pad));
    if (pad) put_u8(b, 0);
    put_bytes(b, num, len);
}

/// Reads a message: each get_ checks there's enough left, and once one
/// fails, `bad` stays set and the rest return zeros.
typedef struct {
    const uint8_t* data;
    size_t len;
    size_t pos;
    bool bad;
} reader_t;

static reader_t reader(const uint8_t* data, size_t len) {
    return (reader_t){data, len, 0, false};
}

static uint8_t get_u8(reader_t* r) {
    if (r->bad || r->pos + 1 > r->len) {
        r->bad = true;
        return 0;
    }
    return r->data[r->pos++];
}

static uint32_t get_u32(reader_t* r) {
    if (r->bad || r->pos + 4 > r->len) {
        r->bad = true;
        return 0;
    }
    const uint8_t* p = r->data + r->pos;
    r->pos += 4;
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/// A string's bytes (not NUL-terminated), and its length in *len.
static const uint8_t* get_string(reader_t* r, uint32_t* len) {
    uint32_t n = get_u32(r);
    if (r->bad || n > r->len - r->pos) {
        r->bad = true;
        *len = 0;
        return (const uint8_t*)"";
    }
    const uint8_t* s = r->data + r->pos;
    r->pos += n;
    *len = n;
    return s;
}

/// A string copied into out, NUL-terminated and cut short to fit.
static void get_cstr(reader_t* r, char* out, size_t max) {
    uint32_t n;
    const uint8_t* s = get_string(r, &n);
    if (n > max - 1) n = max - 1;
    memcpy(out, s, n);
    out[n] = '\0';
}

/// Whether comma-separated `list` (len bytes) contains `name`.
static bool list_has(const uint8_t* list, size_t len, const char* name) {
    size_t n = strlen(name);
    size_t i = 0;
    while (i <= len) {
        size_t j = i;
        while (j < len && list[j] != ',') j++;
        if (j - i == n && memcmp(list + i, name, n) == 0) return true;
        i = j + 1;
    }
    return false;
}

// ---- the connection --------------------------------------------------------------------

typedef struct {
    uint8_t key[32];
    uint8_t nonce[12];
} gcm_t;

static uint8_t host_seed[32];
/// The host key as SSH sends it: "ssh-ed25519" and the public key.
static buf_t host_blob;

static struct {
    long tcp;
    // Bytes read from the network and not used yet.
    uint8_t* in;
    size_t in_len, in_cap;
    /// While logging in: when to give up (uptime_ms), else 0.
    uint64_t deadline;
    bool encrypted;
    gcm_t send_key, recv_key;
    uint8_t session_id[32];
    bool have_session_id;
    char client_version[256];
} ssh;

/// Makes room in ssh.in for more of what the network has.
static void grow_in(void) {
    if (ssh.in_cap - ssh.in_len < 4096) {
        size_t cap = ssh.in_cap ? ssh.in_cap * 2 : 65536;
        uint8_t* in = alloc(cap);
        if (!in) fail("out of memory");
        if (ssh.in) {
            memcpy(in, ssh.in, ssh.in_len);
            free(ssh.in);
        }
        ssh.in = in;
        ssh.in_cap = cap;
    }
}

/// Reads more of what the network has into ssh.in. Fails once the client
/// has gone (or, while logging in, takes too long).
static void pump(void) {
    grow_in();
    if (ssh.deadline) {
        uint64_t now = uptime_ms();
        if (now >= ssh.deadline) fail("took too long to log in");
        struct pollfd p = {(int)ssh.tcp, POLLIN, 0};
        if (poll(&p, 1, (int)(ssh.deadline - now)) == 0) fail("took too long to log in");
    }
    ssize_t n = recv((int)ssh.tcp, ssh.in + ssh.in_len, ssh.in_cap - ssh.in_len, 0);
    if (n <= 0) fail("disconnected");
    ssh.in_len += n;
}

/// Takes whatever the network has right now into ssh.in, without waiting.
static void pump_now(void) {
    grow_in();
    ssize_t n = recv((int)ssh.tcp, ssh.in + ssh.in_len, ssh.in_cap - ssh.in_len, MSG_DONTWAIT);
    if (n < 0 && errno == EAGAIN) return;
    if (n <= 0) fail("disconnected");
    ssh.in_len += n;
}

/// Whether ssh.in holds a whole packet (or a garbled one, which reading
/// it will complain about).
static bool packet_waiting(void) {
    if (ssh.in_len < 4) return false;
    uint32_t packet_len = (uint32_t)ssh.in[0] << 24 | (uint32_t)ssh.in[1] << 16 | (uint32_t)ssh.in[2] << 8 | ssh.in[3];
    if (packet_len > MAX_PACKET) return true;
    return ssh.in_len >= 4 + packet_len + (ssh.encrypted ? AES_GCM_TAG_LEN : 0);
}

/// Makes sure ssh.in holds `need` bytes.
static void have(size_t need) {
    while (ssh.in_len < need) pump();
}

static void consume(size_t n) {
    memmove(ssh.in, ssh.in + n, ssh.in_len - n);
    ssh.in_len -= n;
}

static void send_all(const void* data, size_t len) {
    const uint8_t* d = data;
    while (len > 0) {
        ssize_t n = send((int)ssh.tcp, d, len, 0);
        if (n <= 0) fail("disconnected");
        d += n;
        len -= n;
    }
}

/// The next 12-byte nonce: the last 8 bytes count packets (RFC 5647).
static void next_nonce(uint8_t nonce[12]) {
    for (int i = 11; i >= 4; i--)
        if (++nonce[i] != 0) break;
}

static void send_packet(const buf_t* payload) {
    // padding_length, payload and padding fill whole blocks: 8 bytes plain
    // (counting the length field), 16 encrypted (not counting it).
    size_t block = ssh.encrypted ? 16 : 8;
    size_t counted = ssh.encrypted ? 1 + payload->len : 4 + 1 + payload->len;
    size_t pad = block - counted % block;
    if (pad < 4) pad += block;
    uint32_t packet_len = (uint32_t)(1 + payload->len + pad);
    buf_t p = {0};
    put_u32(&p, packet_len);
    put_u8(&p, (uint8_t)pad);
    put_bytes(&p, payload->data, payload->len);
    buf_reserve(&p, pad + AES_GCM_TAG_LEN);
    random_bytes(p.data + p.len, pad);
    p.len += pad;
    if (ssh.encrypted) {
        aead_t a = {ssh.send_key.key, ssh.send_key.nonce, p.data, 4, p.data + 4, packet_len, p.data + p.len};
        if (aes_gcm_seal(&a) < 0) fail("encryption failed");
        p.len += AES_GCM_TAG_LEN;
        next_nonce(ssh.send_key.nonce);
    }
    send_all(p.data, p.len);
    buf_free(&p);
}

/// Tells the client why we're hanging up, then ends the session.
__attribute__((noreturn)) static void disconnect(uint32_t reason, const char* why) {
    buf_t b = {0};
    put_u8(&b, MSG_DISCONNECT);
    put_u32(&b, reason);
    put_cstr(&b, why);
    put_cstr(&b, "");
    send_packet(&b);
    buf_free(&b);
    fail(why);
}

/// Takes the next packet off the network into *out (its payload).
static void recv_raw(buf_t* out) {
    have(4);
    uint32_t packet_len = (uint32_t)ssh.in[0] << 24 | (uint32_t)ssh.in[1] << 16 | (uint32_t)ssh.in[2] << 8 | ssh.in[3];
    size_t block = ssh.encrypted ? 16 : 8;
    if (packet_len < 5 || packet_len > MAX_PACKET || (ssh.encrypted ? packet_len : packet_len + 4) % block != 0)
        fail("sent a garbled packet");
    size_t total = 4 + packet_len + (ssh.encrypted ? AES_GCM_TAG_LEN : 0);
    have(total);
    if (ssh.encrypted) {
        aead_t a = {ssh.recv_key.key, ssh.recv_key.nonce, ssh.in, 4, ssh.in + 4, packet_len, ssh.in + 4 + packet_len};
        if (aes_gcm_open(&a) < 0) fail("a packet failed its integrity check (corrupted or tampered with)");
        next_nonce(ssh.recv_key.nonce);
    }
    uint8_t pad = ssh.in[4];
    if (pad < 4 || pad > packet_len - 1) fail("sent a garbled packet");
    out->len = 0;
    put_bytes(out, ssh.in + 5, packet_len - 1 - pad);
    consume(total);
    if (out->len == 0) fail("sent an empty packet");
}

static void kex(const uint8_t* client_kexinit, size_t client_kexinit_len);

/// The next packet that isn't transport chatter: IGNORE, DEBUG and
/// UNIMPLEMENTED are dropped, DISCONNECT ends the session, and a KEXINIT
/// (the client re-keying) is dealt with here.
static void recv_packet(buf_t* out) {
    for (;;) {
        recv_raw(out);
        switch (out->data[0]) {
        case MSG_IGNORE:
        case MSG_DEBUG:
        case MSG_UNIMPLEMENTED:
            continue;
        case MSG_DISCONNECT:
            fail("disconnected");
        case MSG_KEXINIT:
            if (ssh.have_session_id) {
                kex(out->data, out->len);
                continue;
            }
            return;
        default:
            return;
        }
    }
}

// ---- connecting: versions and key exchange ---------------------------------------------

static void exchange_versions(void) {
    send_all(VERSION "\r\n", strlen(VERSION) + 2);
    size_t n = 0;
    for (;;) {
        have(n + 1);
        if (ssh.in[n] == '\n') break;
        if (++n > 250) fail("isn't an SSH client (its greeting is too long)");
    }
    size_t len = n > 0 && ssh.in[n - 1] == '\r' ? n - 1 : n;
    memcpy(ssh.client_version, ssh.in, len);
    ssh.client_version[len] = '\0';
    consume(n + 1);
    if (strncmp(ssh.client_version, "SSH-2.0-", 8) != 0) fail("isn't an SSH 2 client");
}

/// Our KEXINIT payload.
static void make_kexinit(buf_t* b) {
    uint8_t cookie[16];
    random_bytes(cookie, sizeof cookie);
    put_u8(b, MSG_KEXINIT);
    put_bytes(b, cookie, sizeof cookie);
    put_cstr(b, "curve25519-sha256,curve25519-sha256@libssh.org");
    put_cstr(b, "ssh-ed25519");
    put_cstr(b, "aes256-gcm@openssh.com");
    put_cstr(b, "aes256-gcm@openssh.com");
    // GCM authenticates by itself, so the MAC isn't used; some list is needed.
    put_cstr(b, "hmac-sha2-256");
    put_cstr(b, "hmac-sha2-256");
    put_cstr(b, "none");
    put_cstr(b, "none");
    put_cstr(b, "");
    put_cstr(b, "");
    put_u8(b, 0);
    put_u32(b, 0);
}

/// Checks the client's KEXINIT offers what we need.
static void check_kexinit(const uint8_t* data, size_t len) {
    static const char* const needs[] = {"key exchange curve25519-sha256", "host key type ssh-ed25519",
                                        "cipher aes256-gcm@openssh.com", "cipher aes256-gcm@openssh.com"};
    reader_t r = reader(data, len);
    get_u8(&r);
    r.pos += 16;
    for (int i = 0; i < 4; i++) {
        uint32_t n;
        const uint8_t* list = get_string(&r, &n);
        bool ok = i == 0 ? list_has(list, n, "curve25519-sha256") || list_has(list, n, "curve25519-sha256@libssh.org")
            : i == 1     ? list_has(list, n, "ssh-ed25519")
                         : list_has(list, n, "aes256-gcm@openssh.com");
        if (!ok) {
            char why[128];
            snprintf(why, sizeof why, "the client doesn't offer %s", needs[i]);
            disconnect(DISCONNECT_KEY_EXCHANGE_FAILED, why);
        }
    }
    for (int i = 0; i < 2; i++) get_string(&r, &(uint32_t){0}); // MACs
    for (int i = 0; i < 2; i++) {
        uint32_t n;
        const uint8_t* list = get_string(&r, &n);
        if (!list_has(list, n, "none")) disconnect(DISCONNECT_KEY_EXCHANGE_FAILED, "compression isn't supported");
    }
    if (r.bad) fail("sent a garbled KEXINIT");
}

/// SHA-256(K || H || letter || session_id): one of the keys (RFC 4253 7.2).
static void derive(uint8_t out[32], const buf_t* k_mpint, const uint8_t h[32], char letter) {
    buf_t b = {0};
    put_bytes(&b, k_mpint->data, k_mpint->len);
    put_bytes(&b, h, 32);
    put_u8(&b, (uint8_t)letter);
    put_bytes(&b, ssh.session_id, 32);
    sha256(b.data, b.len, out);
    buf_free(&b);
}

/// A key exchange: the first one, or a re-key the client started (its
/// KEXINIT given). Ends with both sides on new keys.
static void kex(const uint8_t* client_kexinit, size_t client_kexinit_len) {
    buf_t ours = {0}, theirs = {0}, p = {0};
    make_kexinit(&ours);
    send_packet(&ours);
    if (client_kexinit) {
        put_bytes(&theirs, client_kexinit, client_kexinit_len);
    } else {
        recv_packet(&theirs);
        if (theirs.data[0] != MSG_KEXINIT) fail("didn't start with a KEXINIT");
    }
    check_kexinit(theirs.data, theirs.len);

    // KEX_ECDH_INIT: the client's ephemeral key.
    for (;;) {
        recv_raw(&p);
        if (p.data[0] != MSG_IGNORE && p.data[0] != MSG_DEBUG) break;
    }
    if (p.data[0] != MSG_KEX_ECDH_INIT) fail("didn't send its key exchange key");
    reader_t r = reader(p.data, p.len);
    get_u8(&r);
    uint32_t qc_len;
    const uint8_t* qc_data = get_string(&r, &qc_len);
    if (r.bad || qc_len != 32) fail("sent a garbled key exchange key");
    uint8_t q_c[32];
    memcpy(q_c, qc_data, 32);

    // Ours, and the secret we now share.
    uint8_t secret[32], q_s[32], shared[32];
    if (random_bytes(secret, sizeof secret) < 0) fail("no random numbers");
    x25519(q_s, secret, NULL);
    x25519(shared, secret, q_c);
    memset(secret, 0, sizeof secret);
    uint8_t zero[32] = {0};
    if (memcmp(shared, zero, 32) == 0) fail("sent a bad key exchange key");
    buf_t k = {0};
    put_mpint(&k, shared, 32);
    memset(shared, 0, sizeof shared);

    // The exchange hash H, which the host key signs.
    buf_t hb = {0};
    put_cstr(&hb, ssh.client_version);
    put_cstr(&hb, VERSION);
    put_string(&hb, theirs.data, theirs.len);
    put_string(&hb, ours.data, ours.len);
    put_string(&hb, host_blob.data, host_blob.len);
    put_string(&hb, q_c, 32);
    put_string(&hb, q_s, 32);
    put_bytes(&hb, k.data, k.len);
    uint8_t h[32];
    sha256(hb.data, hb.len, h);
    buf_free(&hb);
    if (!ssh.have_session_id) {
        memcpy(ssh.session_id, h, 32);
        ssh.have_session_id = true;
    }
    uint8_t sig[64];
    if (ed25519_sign(sig, host_seed, h, 32) < 0) fail("out of memory");

    buf_t reply = {0}, sig_blob = {0};
    put_cstr(&sig_blob, "ssh-ed25519");
    put_string(&sig_blob, sig, 64);
    put_u8(&reply, MSG_KEX_ECDH_REPLY);
    put_string(&reply, host_blob.data, host_blob.len);
    put_string(&reply, q_s, 32);
    put_string(&reply, sig_blob.data, sig_blob.len);
    send_packet(&reply);
    buf_free(&reply);
    buf_free(&sig_blob);

    // We send with the server-to-client keys, and receive with the others.
    uint8_t iv_cs[32], iv_sc[32];
    gcm_t send_key, recv_key;
    derive(iv_cs, &k, h, 'A');
    derive(iv_sc, &k, h, 'B');
    derive(recv_key.key, &k, h, 'C');
    derive(send_key.key, &k, h, 'D');
    memcpy(recv_key.nonce, iv_cs, 12);
    memcpy(send_key.nonce, iv_sc, 12);
    buf_free(&k);

    buf_t newkeys = {0};
    put_u8(&newkeys, MSG_NEWKEYS);
    send_packet(&newkeys);
    buf_free(&newkeys);
    ssh.send_key = send_key;
    for (;;) {
        recv_raw(&p);
        if (p.data[0] == MSG_NEWKEYS) break;
        if (p.data[0] != MSG_IGNORE && p.data[0] != MSG_DEBUG) fail("didn't finish the key exchange");
    }
    ssh.recv_key = recv_key;
    ssh.encrypted = true;
    buf_free(&ours);
    buf_free(&theirs);
    buf_free(&p);
}

// ---- logging in --------------------------------------------------------------------

static char user[64];
/// Who logged in, and their home folder.
static long login_uid = -1;
static char home[96] = "/";
static bool is_dir(const char* path);

static void auth_failure(void) {
    buf_t b = {0};
    put_u8(&b, MSG_USERAUTH_FAILURE);
    put_cstr(&b, "password");
    put_u8(&b, 0);
    send_packet(&b);
    buf_free(&b);
}

/// Waits for the client to ask for the user-auth service, then for it to
/// log in with the password.
static void log_in(void) {
    buf_t p = {0};
    recv_packet(&p);
    reader_t r = reader(p.data, p.len);
    char service[32];
    get_u8(&r);
    get_cstr(&r, service, sizeof service);
    if (p.data[0] != MSG_SERVICE_REQUEST || strcmp(service, "ssh-userauth") != 0)
        disconnect(DISCONNECT_PROTOCOL_ERROR, "expected a request to log in");
    buf_t accept = {0};
    put_u8(&accept, MSG_SERVICE_ACCEPT);
    put_cstr(&accept, "ssh-userauth");
    send_packet(&accept);
    buf_free(&accept);

    int tries = 0;
    for (int requests = 0; requests < 30; requests++) {
        recv_packet(&p);
        if (p.data[0] != MSG_USERAUTH_REQUEST) disconnect(DISCONNECT_PROTOCOL_ERROR, "expected a login request");
        r = reader(p.data, p.len);
        get_u8(&r);
        char method[32];
        get_cstr(&r, user, sizeof user);
        get_cstr(&r, service, sizeof service);
        get_cstr(&r, method, sizeof method);
        if (r.bad || strcmp(service, "ssh-connection") != 0) {
            auth_failure();
            continue;
        }
        // Other methods ("none", "publickey", ...) are told to use a password.
        if (strcmp(method, "password") != 0) {
            auth_failure();
            continue;
        }
        bool change = get_u8(&r);
        uint32_t len;
        const uint8_t* password = get_string(&r, &len);
        long uid = !r.bad && !change ? user_login(user, (const char*)password, len) : -1;
        // Wipe the password from the packet.
        memset(p.data, 0, p.len);
        if (uid >= 0) {
            // The session runs as them, at home.
            login_uid = uid;
            if (uid == 0) snprintf(home, sizeof home, "/root");
            else snprintf(home, sizeof home, "/home/%s", user);
            if (!is_dir(home)) strcpy(home, "/");
            buf_t b = {0};
            put_u8(&b, MSG_USERAUTH_SUCCESS);
            send_packet(&b);
            buf_free(&b);
            buf_free(&p);
            log_line("%s: logged in as %s", client, user);
            return;
        }
        log_line("%s: wrong name or password for %s", client, user);
        if (++tries >= PASSWORD_TRIES) disconnect(DISCONNECT_NO_MORE_AUTH_METHODS, "too many wrong passwords");
        auth_failure();
    }
    disconnect(DISCONNECT_NO_MORE_AUTH_METHODS, "too many login attempts");
}

// ---- the channel -----------------------------------------------------------------------
// One session channel. Its data arrives through handle_packet into `input`;
// output goes out through channel_send, within the client's window.

static struct {
    bool open;
    uint32_t remote;
    uint64_t remote_window;
    uint32_t remote_max_packet;
    /// How much the client may still send before we adjust the window.
    uint32_t local_window;
    /// It asked for a terminal (pty-req): its type, size and echo mode.
    bool pty;
    char term[64];
    struct winsize size;
    /// The client turned echo off in its terminal modes (it shows what's
    /// typed itself, as KOS's ssh does).
    bool no_echo;
    /// "shell" or "exec" has been asked for.
    bool started;
    char exec[EXEC_MAX];
    bool remote_eof;
    // Typed bytes not handed to the program yet.
    uint8_t* input;
    size_t input_len, input_cap;
} chan;

/// The session's program and our ends of its terminal or pipes (-1 once
/// closed): with a terminal, `master`; without, `in`, `out` and `err`.
static struct {
    int master;
    int in, out, err;
} session = {-1, -1, -1, -1};

static void channel_simple(uint8_t msg) {
    buf_t b = {0};
    put_u8(&b, msg);
    put_u32(&b, chan.remote);
    send_packet(&b);
    buf_free(&b);
}

static void take_input(const uint8_t* data, size_t len) {
    if (chan.input_len + len > chan.input_cap) {
        size_t cap = chan.input_cap ? chan.input_cap * 2 : 4096;
        while (cap < chan.input_len + len) cap *= 2;
        uint8_t* in = alloc(cap);
        if (!in) fail("out of memory");
        if (chan.input) {
            memcpy(in, chan.input, chan.input_len);
            free(chan.input);
        }
        chan.input = in;
        chan.input_cap = cap;
    }
    memcpy(chan.input + chan.input_len, data, len);
    chan.input_len += len;
}

static void handle_channel_open(reader_t* r) {
    char type[32];
    get_cstr(r, type, sizeof type);
    uint32_t sender = get_u32(r);
    uint32_t window = get_u32(r);
    uint32_t max_packet = get_u32(r);
    buf_t b = {0};
    if (r->bad || strcmp(type, "session") != 0 || chan.open) {
        // Port forwarding and a second session aren't offered.
        put_u8(&b, MSG_CHANNEL_OPEN_FAILURE);
        put_u32(&b, sender);
        put_u32(&b, strcmp(type, "session") == 0 ? 1 : 3); // administratively prohibited / unknown type
        put_cstr(&b, strcmp(type, "session") == 0 ? "one session at a time" : "only sessions are offered");
        put_cstr(&b, "");
    } else {
        chan.open = true;
        chan.remote = sender;
        chan.remote_window = window;
        chan.remote_max_packet = max_packet ? max_packet : MAX_DATA;
        chan.local_window = WINDOW;
        put_u8(&b, MSG_CHANNEL_OPEN_CONFIRMATION);
        put_u32(&b, sender);
        put_u32(&b, 0);
        put_u32(&b, WINDOW);
        put_u32(&b, MAX_DATA);
    }
    send_packet(&b);
    buf_free(&b);
}

static void handle_channel_request(reader_t* r) {
    char name[64];
    get_cstr(r, name, sizeof name);
    bool want_reply = get_u8(r);
    bool ok = false;
    if (strcmp(name, "pty-req") == 0 && !chan.started) {
        get_cstr(r, chan.term, sizeof chan.term);
        chan.size.ws_col = (unsigned short)get_u32(r);
        chan.size.ws_row = (unsigned short)get_u32(r);
        chan.size.ws_xpixel = (unsigned short)get_u32(r);
        chan.size.ws_ypixel = (unsigned short)get_u32(r);
        // Terminal modes: opcode bytes with a u32 each, up to 0 (or 160+).
        uint32_t len;
        const uint8_t* modes = get_string(r, &len);
        for (uint32_t i = 0; modes && i + 5 <= len && modes[i] != 0 && modes[i] < 160; i += 5) {
            uint32_t value = (uint32_t)modes[i + 1] << 24 | modes[i + 2] << 16 | modes[i + 3] << 8 | modes[i + 4];
            if (modes[i] == 53) chan.no_echo = value == 0; // ECHO
        }
        chan.pty = ok = !r->bad;
    } else if (strcmp(name, "window-change") == 0) {
        chan.size.ws_col = (unsigned short)get_u32(r);
        chan.size.ws_row = (unsigned short)get_u32(r);
        chan.size.ws_xpixel = (unsigned short)get_u32(r);
        chan.size.ws_ypixel = (unsigned short)get_u32(r);
        // The shell's terminal changes size (it gets SIGWINCH).
        if (!r->bad && session.master >= 0) ioctl(session.master, TIOCSWINSZ, &chan.size);
        ok = !r->bad;
    } else if (strcmp(name, "shell") == 0 && !chan.started) {
        chan.started = ok = true;
    } else if (strcmp(name, "exec") == 0 && !chan.started) {
        get_cstr(r, chan.exec, sizeof chan.exec);
        chan.started = ok = !r->bad && chan.exec[0];
    } else if (strcmp(name, "env") == 0) {
        ok = true; // noted, and ignored
    }
    if (want_reply) channel_simple(ok ? MSG_CHANNEL_SUCCESS : MSG_CHANNEL_FAILURE);
}

/// Deals with one packet from the client.
static void handle_packet(const buf_t* p) {
    reader_t r = reader(p->data, p->len);
    uint8_t msg = get_u8(&r);
    if (msg == MSG_GLOBAL_REQUEST) {
        get_string(&r, &(uint32_t){0});
        if (get_u8(&r)) {
            buf_t b = {0};
            put_u8(&b, MSG_REQUEST_FAILURE);
            send_packet(&b);
            buf_free(&b);
        }
        return;
    }
    if (msg == MSG_CHANNEL_OPEN) {
        handle_channel_open(&r);
        return;
    }
    if (msg < MSG_CHANNEL_WINDOW_ADJUST || msg > MSG_CHANNEL_FAILURE) {
        buf_t b = {0};
        put_u8(&b, MSG_UNIMPLEMENTED);
        put_u32(&b, 0);
        send_packet(&b);
        buf_free(&b);
        return;
    }
    get_u32(&r); // our channel: there's only the one
    if (!chan.open) fail("used a channel it hadn't opened");
    switch (msg) {
    case MSG_CHANNEL_WINDOW_ADJUST:
        chan.remote_window += get_u32(&r);
        break;
    case MSG_CHANNEL_DATA: {
        uint32_t len;
        const uint8_t* data = get_string(&r, &len);
        if (r.bad || len > chan.local_window) fail("sent more than its window");
        chan.local_window -= len;
        take_input(data, len);
        // Let it send more once it's used half.
        if (chan.local_window < WINDOW / 2) {
            buf_t b = {0};
            put_u8(&b, MSG_CHANNEL_WINDOW_ADJUST);
            put_u32(&b, chan.remote);
            put_u32(&b, WINDOW - chan.local_window);
            send_packet(&b);
            buf_free(&b);
            chan.local_window = WINDOW;
        }
        break;
    }
    case MSG_CHANNEL_EOF:
        chan.remote_eof = true;
        break;
    case MSG_CHANNEL_CLOSE:
        channel_simple(MSG_CHANNEL_CLOSE);
        fail("logged out");
    case MSG_CHANNEL_REQUEST:
        handle_channel_request(&r);
        break;
    default:
        break; // EXTENDED_DATA, SUCCESS, FAILURE: nothing to do
    }
}

/// Waits for the next packet from the client and deals with it.
static void wait_packet(void) {
    buf_t p = {0};
    recv_packet(&p);
    handle_packet(&p);
    buf_free(&p);
}

/// Sends data to the client (as stderr if `err`), waiting while its
/// window is full.
static void channel_send(const void* data, size_t len, bool err) {
    const uint8_t* d = data;
    while (len > 0) {
        while (chan.remote_window == 0) wait_packet();
        size_t n = len;
        if (n > chan.remote_window) n = chan.remote_window;
        if (n > chan.remote_max_packet) n = chan.remote_max_packet;
        if (n > MAX_DATA) n = MAX_DATA;
        buf_t b = {0};
        put_u8(&b, err ? MSG_CHANNEL_EXTENDED_DATA : MSG_CHANNEL_DATA);
        put_u32(&b, chan.remote);
        if (err) put_u32(&b, 1); // stderr
        put_string(&b, d, n);
        send_packet(&b);
        buf_free(&b);
        chan.remote_window -= n;
        d += n;
        len -= n;
    }
}

/// Ends the session the polite way: the exit status, EOF and CLOSE.
__attribute__((noreturn)) static void finish(int status) {
    buf_t b = {0};
    put_u8(&b, MSG_CHANNEL_REQUEST);
    put_u32(&b, chan.remote);
    put_cstr(&b, "exit-status");
    put_u8(&b, 0);
    put_u32(&b, (uint32_t)status);
    send_packet(&b);
    buf_free(&b);
    channel_simple(MSG_CHANNEL_EOF);
    channel_simple(MSG_CHANNEL_CLOSE);
    // The client answers with its CLOSE (handle_packet then ends the session).
    for (;;) wait_packet();
}

// ---- the session ----------------------------------------------------------------------

static bool is_dir(const char* path) {
    int count;
    fs_entry_t* entries = fs_list(path, &count);
    if (!entries) return false;
    free(entries);
    return true;
}

/// Starts /bin/sh as the user: a login shell, or `sh -c` for an exec
/// request; on a pseudo-terminal if the client asked for one, else on pipes.
static void start_shell(void) {
    int fds[6] = {-1, -1, -1, -1, -1, -1};
    if (chan.pty) {
        if (chan.size.ws_row == 0) chan.size.ws_row = 24;
        if (chan.size.ws_col == 0) chan.size.ws_col = 80;
        if (openpty(&fds[0], &fds[1], NULL, NULL, &chan.size) < 0) fail("can't make a terminal");
        if (chan.no_echo) {
            struct termios t;
            tcgetattr(fds[1], &t);
            t.c_lflag &= ~ECHO;
            tcsetattr(fds[1], TCSANOW, &t);
        }
    } else if (pipe(&fds[0]) < 0 || pipe(&fds[2]) < 0 || pipe(&fds[4]) < 0) {
        fail("can't make pipes");
    }
    char env_home[128], env_user[96], env_logname[96], env_term[96], env_ps1[160];
    // The prompt the old built-in shell had: user@host:folder$ (# for root).
    utsname_t u;
    uname(&u);
    snprintf(env_ps1, sizeof env_ps1, "PS1=%s@%s:${PWD}%s ", user, u.nodename, login_uid == 0 ? "#" : "$");
    snprintf(env_home, sizeof env_home, "HOME=%s", home);
    snprintf(env_user, sizeof env_user, "USER=%s", user);
    snprintf(env_logname, sizeof env_logname, "LOGNAME=%s", user);
    snprintf(env_term, sizeof env_term, "TERM=%s", chan.term[0] ? chan.term : "dumb");
    char* envp[] = {env_home, env_user, env_logname, "SHELL=/bin/sh", "PATH=/bin", env_term, env_ps1, NULL};
    char* login[] = {"-sh", NULL};
    char* command[] = {"sh", "-c", chan.exec, NULL};

    pid_t pid = fork();
    if (pid < 0) fail("can't start a shell (fork failed)");
    if (pid == 0) {
        close((int)ssh.tcp);
        if (chan.pty) {
            close(fds[0]);
            if (login_tty(fds[1]) < 0) _exit(126);
        } else {
            setsid();
            dup2(fds[0], 0);
            dup2(fds[3], 1);
            dup2(fds[5], 2);
            for (int i = 0; i < 6; i++) close(fds[i]);
        }
        if (setuid((uid_t)login_uid) < 0) _exit(126);
        chdir(home);
        execve("/bin/sh", chan.exec[0] ? command : login, envp);
        const char* why = "sshd: can't run /bin/sh\n";
        write(2, why, strlen(why));
        _exit(127);
    }
    shell_pid = pid;
    if (chan.pty) {
        close(fds[1]);
        session.master = fds[0];
    } else {
        close(fds[0]);
        close(fds[3]);
        close(fds[5]);
        session.in = fds[1];
        session.out = fds[2];
        session.err = fds[4];
    }
}

/// Hands what the client typed to the shell, as much as it takes now.
static void feed_shell(void) {
    int to = chan.pty ? session.master : session.in;
    if (to < 0) {
        chan.input_len = 0;
        return;
    }
    while (chan.input_len > 0) {
        ssize_t n = fd_write_now(to, chan.input, chan.input_len);
        if (n == -2) break;
        if (n <= 0) {
            // It's stopped reading.
            chan.input_len = 0;
            break;
        }
        memmove(chan.input, chan.input + n, chan.input_len - n);
        chan.input_len -= n;
    }
    if (chan.remote_eof && chan.input_len == 0 && !chan.pty && session.in >= 0) {
        close(session.in);
        session.in = -1;
    }
}

/// Sends what's waiting in `*fd` to the client (as stderr if `err`),
/// closing it once it's at its end.
static void forward(int* fd, bool err) {
    uint8_t buf[MAX_DATA];
    ssize_t n = fd_read_now(*fd, buf, sizeof buf);
    if (n == -2) return;
    if (n <= 0) {
        close(*fd);
        *fd = -1;
        return;
    }
    channel_send(buf, n, err);
}

static volatile sig_atomic_t child_ended;

static void on_child(int sig) {
    (void)sig;
    child_ended = 1;
}

/// Passes bytes between the client and the shell until the shell ends
/// (and, without a terminal, its output does), then says how it ended.
static void relay(void) {
    bool shell_running = true;
    int status = 0;
    for (;;) {
        while (packet_waiting()) wait_packet();
        feed_shell();
        if (shell_running && waitpid(shell_pid, &status, WNOHANG) == shell_pid) shell_running = false;
        bool output_open = chan.pty ? session.master >= 0 : (session.out >= 0 || session.err >= 0);
        // With a terminal, the session is over when the shell is (what
        // it left in the background is hung up on); without, once its
        // output ends too.
        if (!shell_running && (chan.pty || !output_open)) break;
        struct pollfd p[4];
        int n = 0;
        p[n++] = (struct pollfd){(int)ssh.tcp, POLLIN, 0};
        int outputs[2] = {chan.pty ? session.master : session.out, chan.pty ? -1 : session.err};
        for (int i = 0; i < 2; i++)
            if (outputs[i] >= 0) p[n++] = (struct pollfd){outputs[i], POLLIN, 0};
        int to = chan.pty ? session.master : session.in;
        if (chan.input_len > 0 && to >= 0) p[n++] = (struct pollfd){to, POLLOUT, 0};
        // SIGCHLD cuts the wait short; the timeout is in case it's missed.
        child_ended = 0;
        if (poll(p, n, shell_running ? 1000 : 50) < 0 && errno != EINTR) fail("poll failed");
        if (p[0].revents) pump_now();
        if (chan.pty) {
            if (session.master >= 0) forward(&session.master, false);
        } else {
            if (session.out >= 0) forward(&session.out, false);
            if (session.err >= 0) forward(&session.err, true);
        }
    }
    // What it printed last.
    if (chan.pty && session.master >= 0) {
        for (int i = 0; i < 64 && session.master >= 0; i++) {
            uint8_t buf[MAX_DATA];
            ssize_t got = fd_read_now(session.master, buf, sizeof buf);
            if (got <= 0) break;
            channel_send(buf, got, false);
        }
    }
    shell_pid = 0;
    finish(WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status));
}

/// Everything from one client: logging in, then its session.
static void serve(void) {
    exchange_versions();
    kex(NULL, 0);
    log_in();
    ssh.deadline = 0;
    // Wait for it to open a session and ask for a shell or a command.
    while (!chan.started) wait_packet();
    if (chan.exec[0]) log_line("%s: %s runs %s", client, user, chan.exec);
    else log_line("%s: %s starts a shell%s", client, user, chan.pty ? " on a terminal" : "");
    start_shell();
    relay();
}

// ---- starting up --------------------------------------------------------------------------

static void load_host_key(void) {
    fs_mkdir("/.kos");
    fs_mkdir(SSH_DIR);
    // Only root may see the host key and the log.
    if (fs_chmod(SSH_DIR, 0, 0) < 0) fail("can't make " SSH_DIR " private");
    if (fs_read(HOST_KEY, host_seed, sizeof host_seed) != sizeof host_seed) {
        if (random_bytes(host_seed, sizeof host_seed) < 0) fail("can't make a host key: no random numbers (under ACCEL=hvf there are none yet)");
        if (fs_write(HOST_KEY, host_seed, sizeof host_seed) < 0) fail("can't save the host key");
        log_line("sshd: made a new host key");
    }
    uint8_t pk[32];
    ed25519_public_key(pk, host_seed);
    put_cstr(&host_blob, "ssh-ed25519");
    put_string(&host_blob, pk, 32);
    uint8_t digest[32];
    sha256(host_blob.data, host_blob.len, digest);
    char fingerprint[48];
    base64(fingerprint, digest, 32);
    fingerprint[43] = '\0'; // OpenSSH leaves off the '='
    log_line("sshd: host key ED25519 SHA256:%s", fingerprint);
}

void _start(void) {
    char* argv[8];
    int argc = get_argv(argv, 8);
    int port = DEFAULT_PORT;
    if (argc == 2 && strcmp(argv[0], "-p") == 0) {
        port = atoi(argv[1]);
    } else if (argc != 0) {
        writeln("Usage: bg sshd [-p port]   serve SSH on port (22 if not given), as root");
        exit(0);
    }
    if (port < 1 || port > 65535) fail("bad port");
    if (getuid() != 0) {
        writeln("sshd: run it as root (su, then bg sshd), so it can log people in as themselves");
        exit(1);
    }
    load_host_key();
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (listener < 0 || bind(listener, (struct sockaddr*)&addr, sizeof addr) < 0 || listen(listener, 8) < 0) {
        char why[160];
        snprintf(why, sizeof why, "can't listen on port %d: %s", port, strerror(errno));
        fail(why);
    }
    signal(SIGCHLD, on_child);
    log_line("sshd: listening on port %d (pid %d)", port, getpid());
    for (;;) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof from;
        int conn = accept(listener, (struct sockaddr*)&from, &from_len);
        // Sessions that have ended.
        while (waitpid(-1, NULL, WNOHANG) > 0) {}
        if (conn < 0) {
            if (errno == EINTR) continue;
            fail("accepting failed");
        }
        char host[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &from.sin_addr, host, sizeof host);
        pid_t pid = fork();
        if (pid == 0) {
            close(listener);
            in_session = true;
            ssh.tcp = conn;
            ssh.deadline = uptime_ms() + LOGIN_MS;
            snprintf(client, sizeof client, "%s:%d", host, ntohs(from.sin_port));
            log_line("%s: connected (pid %d)", client, getpid());
            serve();
            exit(0);
        }
        if (pid < 0) log_line("sshd: can't serve %s: fork failed", host);
        close(conn);
    }
}

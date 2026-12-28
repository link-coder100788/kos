#ifndef C_ERRNO_H
#define C_ERRNO_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Why the last failed call failed (set by the file functions in stdio.h,
// fcntl.h and unistd.h). strerror(errno) (string.h) says it in words.
// Each thread has its own.

int* __errno_location(void) __KOS_NOTHROW;
#define errno (*__errno_location())

// Linux's numbers.
#define EPERM 1         // only root (or the owner) may
#define ENOENT 2        // no such file
#define ESRCH 3         // no such process
#define EINTR 4         // interrupted
#define EIO 5           // the disk said no
#define ENXIO 6         // no such device
#define E2BIG 7         // too many arguments
#define ENOEXEC 8       // not a program
#define EBADF 9         // not an open file
#define ECHILD 10       // no such child process
#define EAGAIN 11       // nothing yet: try again
#define EWOULDBLOCK EAGAIN
#define ENOMEM 12       // out of memory
#define EACCES 13       // not allowed (e.g. writing a file opened to read)
#define EFAULT 14       // a bad pointer
#define EBUSY 16        // in use
#define EEXIST 17       // already exists
#define EXDEV 18        // across devices
#define ENODEV 19       // no such device
#define ENOTDIR 20      // not a folder
#define EISDIR 21       // is a folder
#define EINVAL 22       // a bad argument
#define ENFILE 23       // too many open files in the system
#define EMFILE 24       // too many open files
#define ENOTTY 25       // not a terminal
#define EFBIG 27        // file too big
#define ENOSPC 28       // the disk is full
#define ESPIPE 29       // can't seek (a pipe or the console)
#define EROFS 30        // read-only
#define EMLINK 31       // too many links
#define EPIPE 32        // nothing reads from the pipe any more
#define EDOM 33         // outside a maths function's domain
#define ERANGE 34       // a number too big to hold
#define EDEADLK 35      // would deadlock
#define ENAMETOOLONG 36 // a name too long
#define ENOSYS 38       // KOS can't do that
#define EOVERFLOW 75    // a value too big for its type
#define EILSEQ 84       // bytes that aren't a character (not UTF-8)
#define ENOTEMPTY 39    // the folder isn't empty
#define ELOOP 40        // too many links to follow
#define ENOTSUP 95      // not supported
#define EOPNOTSUPP ENOTSUP
#define ENOTSOCK 88     // not a socket
#define EDESTADDRREQ 89 // the socket has nowhere to send to
#define EMSGSIZE 90     // the datagram is too big
#define EPROTOTYPE 91   // wrong protocol for the socket
#define ENOPROTOOPT 92  // no such socket option
#define EPROTONOSUPPORT 93 // protocol not supported
#define EAFNOSUPPORT 97 // address family not supported (only AF_INET)
#define EADDRINUSE 98   // the address is in use
#define EADDRNOTAVAIL 99 // that address isn't this machine's
#define ENETDOWN 100    // the network is down
#define ENETUNREACH 101 // the network can't be reached
#define ECONNABORTED 103 // the connection was aborted
#define ECONNRESET 104  // the connection was reset
#define ENOBUFS 105     // no buffer space
#define EISCONN 106     // already connected
#define ENOTCONN 107    // not connected
#define ESHUTDOWN 108   // the socket was shut down
#define ETIMEDOUT 110   // timed out
#define ECONNREFUSED 111 // the connection was refused
#define EHOSTUNREACH 113 // the host can't be reached
#define EALREADY 114    // already in progress
#define EINPROGRESS 115 // in progress

// The rest of POSIX's codes (and a few common Linux ones), with Linux's
// numbers. KOS itself doesn't give these, but software checks for them.
#define ETXTBSY 26      // a program's file is busy
#define ENOLCK 37       // no locks available
#define ENOMSG 42       // no message of the wanted type
#define EIDRM 43        // the identifier was removed
#define ENOSTR 60       // not a stream
#define ENODATA 61      // no data available
#define ETIME 62        // a timer expired
#define ENOSR 63        // out of stream resources
#define EREMOTE 66      // the object is remote
#define ENOLINK 67      // the link was severed
#define EPROTO 71       // a protocol error
#define EMULTIHOP 72    // a multihop was attempted
#define EBADMSG 74      // a bad message
#define ESOCKTNOSUPPORT 94 // socket type not supported
#define EPFNOSUPPORT 96 // protocol family not supported
#define ENETRESET 102   // the network dropped the connection
#define ETOOMANYREFS 109 // too many references
#define EHOSTDOWN 112   // the host is down
#define ESTALE 116      // a stale file handle
#define EDQUOT 122      // disk quota exceeded
#define ECANCELED 125   // cancelled
#define EOWNERDEAD 130  // a robust mutex's owner died
#define ENOTRECOVERABLE 131 // the state can't be recovered

// The highest errno value (as on the BSDs; strerror handles any number).
#define ELAST 131

__KOS_END_C
#endif //C_ERRNO_H

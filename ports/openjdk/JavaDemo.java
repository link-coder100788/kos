// Java on KOS: the language and java.base, tried. Records, lambdas and
// streams; exceptions, including the ones the JVM throws itself (null
// pointers, array bounds, a stack overflow); threads; files; sockets on
// loopback (127.0.0.1), through a Selector; a loop hot enough for the JIT;
// time; big numbers; Unicode.
// Prints "java ok" if everything worked, else what didn't. build.sh
// compiles it into /jdk/demo, and the kernel's tests run it.
import java.math.BigInteger;
import java.net.InetSocketAddress;
import java.nio.ByteBuffer;
import java.nio.channels.SelectionKey;
import java.nio.channels.Selector;
import java.nio.channels.ServerSocketChannel;
import java.nio.channels.SocketChannel;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.time.LocalDate;
import java.util.ArrayList;
import java.util.List;
import java.util.TreeMap;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.stream.Collectors;
import java.util.stream.IntStream;
import java.util.stream.LongStream;

public class JavaDemo {
    static int failures;

    static void check(boolean ok, String what) {
        if (!ok) {
            System.out.println("FAIL: " + what);
            failures++;
        }
    }

    record Point(int x, int y) {}

    static int depth;

    // Hot enough that the JIT compiles it (C1, then C2): the primes up to n.
    static int sieve(int n) {
        boolean[] composite = new boolean[n + 1];
        int count = 0;
        for (int i = 2; i <= n; i++) {
            if (!composite[i]) {
                count++;
                for (long j = (long) i * i; j <= n; j += i) composite[(int) j] = true;
            }
        }
        return count;
    }

    static void recurse() {
        depth++;
        recurse();
    }

    // A server on a free port of 127.0.0.1, and a client connecting to it:
    // the client sends "ping", the server answers "PING".
    static void sockets() throws Exception {
        try (Selector selector = Selector.open();
             ServerSocketChannel server = ServerSocketChannel.open()) {
            server.bind(new InetSocketAddress("127.0.0.1", 0));
            int port = ((InetSocketAddress) server.getLocalAddress()).getPort();
            server.configureBlocking(false);
            server.register(selector, SelectionKey.OP_ACCEPT);
            Thread client = new Thread(() -> {
                try (SocketChannel c = SocketChannel.open(new InetSocketAddress("127.0.0.1", port))) {
                    c.write(ByteBuffer.wrap("ping".getBytes(StandardCharsets.UTF_8)));
                    ByteBuffer reply = ByteBuffer.allocate(16);
                    while (reply.position() < 4 && c.read(reply) >= 0) {}
                    check(new String(reply.array(), 0, reply.position(), StandardCharsets.UTF_8).equals("PING"), "socket reply");
                } catch (Exception e) {
                    check(false, "client: " + e);
                }
            });
            client.start();
            boolean echoed = false;
            long deadline = System.currentTimeMillis() + 20_000;
            while (!echoed && System.currentTimeMillis() < deadline) {
                selector.select(1000);
                for (SelectionKey key : selector.selectedKeys()) {
                    if (key.isAcceptable()) {
                        SocketChannel s = server.accept();
                        if (s != null) {
                            s.configureBlocking(false);
                            s.register(selector, SelectionKey.OP_READ);
                        }
                    } else if (key.isReadable()) {
                        SocketChannel s = (SocketChannel) key.channel();
                        ByteBuffer in = ByteBuffer.allocate(16);
                        if (s.read(in) > 0) {
                            String got = new String(in.array(), 0, in.position(), StandardCharsets.UTF_8);
                            s.write(ByteBuffer.wrap(got.toUpperCase().getBytes(StandardCharsets.UTF_8)));
                            echoed = true;
                        }
                    }
                }
                selector.selectedKeys().clear();
            }
            client.join();
            check(echoed, "selector saw the client's message");
        }
    }

    public static void main(String[] args) throws Exception {
        check("KOS".equals(System.getProperty("os.name")), "os.name is " + System.getProperty("os.name"));

        // Records, streams, collections.
        List<Point> pts = IntStream.range(0, 10).mapToObj(i -> new Point(i, i * i)).collect(Collectors.toList());
        check(pts.stream().mapToInt(Point::y).sum() == 285 && pts.get(3).toString().equals("Point[x=3, y=9]"), "records and streams");
        TreeMap<String, Integer> counts = new TreeMap<>();
        for (String w : "the quick brown fox jumps over the lazy dog the end".split(" ")) counts.merge(w, 1, Integer::sum);
        check(counts.get("the") == 3 && counts.firstKey().equals("brown"), "TreeMap: " + counts);

        // Exceptions the JVM throws.
        try {
            Object o = null;
            o.toString();
            check(false, "no NullPointerException");
        } catch (NullPointerException e) {
        }
        try {
            int[] a = new int[2];
            a[5] = 1;
            check(false, "no ArrayIndexOutOfBoundsException");
        } catch (ArrayIndexOutOfBoundsException e) {
            check(e.getMessage().equals("Index 5 out of bounds for length 2"), "AIOOBE message: " + e.getMessage());
        }
        try {
            recurse();
        } catch (StackOverflowError e) {
            check(depth > 1000, "StackOverflowError after " + depth);
        }

        // Threads.
        ExecutorService pool = Executors.newFixedThreadPool(4);
        List<Future<Long>> parts = new ArrayList<>();
        for (int t = 0; t < 4; t++) {
            final long start = t * 250_000L;
            parts.add(pool.submit(() -> LongStream.range(start, start + 250_000).sum()));
        }
        long total = 0;
        for (Future<Long> f : parts) total += f.get();
        pool.shutdown();
        check(total == 499999500000L, "threads summed " + total);

        // Files.
        Path p = Files.createTempFile(Path.of(System.getProperty("user.home")), "java-demo", ".txt");
        Files.writeString(p, "written by Java\nline two é\n");
        check(Files.readAllLines(p).equals(List.of("written by Java", "line two é")) && Files.size(p) == 28,
              "files: " + Files.readAllLines(p) + ", " + Files.size(p) + " bytes");
        Files.delete(p);
        check(!Files.exists(p), "file deleted");

        // Sockets on loopback, through a Selector (poll underneath).
        sockets();

        // Compiled code: the same answer every time, however it's run.
        int primes = 0;
        for (int r = 0; r < 20; r++) primes += sieve(1_000_000);
        check(primes == 20 * 78498, "sieve: " + primes);

        // Time, big numbers, Unicode.
        check(LocalDate.now().getYear() >= 2026 && System.nanoTime() > 0, "time");
        check(BigInteger.TWO.pow(100).toString().equals("1267650600228229401496703205376"), "BigInteger");
        check(String.format("%.3f|%,d", Math.PI, 1234567).equals("3.142|1,234,567"), "String.format");
        String s = "héllo 世界";
        check(s.getBytes(StandardCharsets.UTF_8).length == 13 && s.toUpperCase().equals("HÉLLO 世界"), "Unicode");

        if (failures > 0) {
            System.out.println("java: " + failures + " failed");
            System.exit(1);
        }
        System.out.println("java ok");
    }
}

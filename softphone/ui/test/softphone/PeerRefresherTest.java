package softphone;

import java.io.IOException;
import java.time.Duration;
import java.util.List;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

public final class PeerRefresherTest {
    private static int failures = 0;

    private static void check(boolean ok, String what) {
        if (!ok) {
            System.out.println("FAIL " + what);
            failures++;
        }
    }

    private static final Peer BOB = new Peer("sip:bob@h", "Bob");
    private static final Peer CAROL = new Peer("sip:carol@h", "Carol");

    private record Seen(String what, long at) {
    }

    // a new login must not wait out the long pause after a refused one
    private static void refreshNow() throws Exception {
        BlockingQueue<Long> fetched = new LinkedBlockingQueue<>();
        PeerRefresher refresher = new PeerRefresher(() -> {
            fetched.add(System.nanoTime());
            throw new PeerList.RefusedException("HTTP 401");
        }, new PeerRefresher.Listener() {
            @Override
            public void onPeers(List<Peer> peers) {
            }

            @Override
            public void onProblem(String message) {
            }
        }, Duration.ofSeconds(60), Duration.ofSeconds(60), Duration.ofSeconds(60));
        Thread t = new Thread(refresher);
        t.setDaemon(true);
        t.start();
        check(fetched.poll(2, TimeUnit.SECONDS) != null, "first fetch");
        check(fetched.poll(300, TimeUnit.MILLISECONDS) == null, "then waits");
        refresher.refreshNow();
        check(fetched.poll(2, TimeUnit.SECONDS) != null, "fetches at once");
        check(fetched.poll(300, TimeUnit.MILLISECONDS) == null, "once");
        t.interrupt();
        t.join(2000);
        check(!t.isAlive(), "still stops");
    }

    // Runs the refresher over scripted answers: a list, or an exception to throw.
    private static BlockingQueue<Seen> run(Object... answers) {
        BlockingQueue<Seen> seen = new LinkedBlockingQueue<>();
        int[] next = {0};
        PeerRefresher refresher = new PeerRefresher(() -> {
            Object a = answers[Math.min(next[0]++, answers.length - 1)];
            if (a instanceof IOException e) {
                throw e;
            }
            @SuppressWarnings("unchecked")
            List<Peer> peers = (List<Peer>) a;
            return peers;
        }, new PeerRefresher.Listener() {
            @Override
            public void onPeers(List<Peer> peers) {
                seen.add(new Seen("peers " + peers.size(), System.nanoTime()));
            }

            @Override
            public void onProblem(String message) {
                seen.add(new Seen(message, System.nanoTime()));
            }
        }, Duration.ofMillis(300), Duration.ofMillis(100), Duration.ofMillis(800));
        Thread t = new Thread(refresher);
        t.setDaemon(true);
        t.start();
        return seen;
    }

    private static long expect(BlockingQueue<Seen> q, String what) throws InterruptedException {
        Seen s = q.poll(3, TimeUnit.SECONDS);
        check(s != null && s.what().equals(what), "got " + (s == null ? "nothing" : s.what()) + ", want " + what);
        return s == null ? 0 : s.at();
    }

    private static long ms(long from, long to) {
        return (to - from) / 1_000_000;
    }

    public static void main(String[] args) throws Exception {
        refreshNow();
        // refreshed at the interval, every time
        var q = run(List.of(BOB), List.of(BOB, CAROL));
        long a = expect(q, "peers 1");
        long b = expect(q, "peers 2");
        long c = expect(q, "peers 2");
        check(ms(a, b) >= 250 && ms(b, c) >= 250, "interval " + ms(a, b) + " " + ms(b, c));

        // failures: retried sooner, doubling, then the normal interval again
        IOException down = new IOException("connection refused");
        q = run(down, down, down, List.of(BOB), down);
        a = expect(q, PeerRefresher.CANNOT_LOAD);
        b = expect(q, PeerRefresher.CANNOT_LOAD);
        c = expect(q, PeerRefresher.CANNOT_LOAD);
        long d = expect(q, "peers 1");
        check(ms(a, b) >= 80 && ms(a, b) < 190, "first retry " + ms(a, b));
        check(ms(b, c) >= 180 && ms(c, d) >= 380, "doubling " + ms(b, c) + " " + ms(c, d));
        a = expect(q, PeerRefresher.CANNOT_REFRESH);  // there is an old list to keep
        check(ms(d, a) >= 250, "back to the interval " + ms(d, a));

        // a refused login waits the longest: do not get the address banned
        q = run(new PeerList.RefusedException("HTTP 401"));
        a = expect(q, PeerRefresher.REFUSED);
        b = expect(q, PeerRefresher.REFUSED);
        check(ms(a, b) >= 750, "refused " + ms(a, b));

        if (failures > 0) System.exit(1);
        System.out.println("PeerRefresher: all tests passed");
        System.exit(0);
    }
}

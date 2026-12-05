package softphone;

import java.io.IOException;
import java.time.Duration;
import java.util.List;
import java.util.concurrent.Semaphore;
import java.util.concurrent.TimeUnit;

/**
 * Fetches the peer list again and again. After a failure it tries sooner,
 * doubling the wait; after a refused login it waits the longest, so a wrong
 * password does not get the address banned.
 */
public final class PeerRefresher implements Runnable {
    public static final String CANNOT_LOAD = "Cannot load the peer list, retrying";
    public static final String CANNOT_REFRESH = "Cannot refresh the peer list, showing the old one";
    public static final String REFUSED = "Peer list login refused";

    public interface Source {
        List<Peer> fetch() throws IOException, InterruptedException;
    }

    /** Called on the refreshing thread. */
    public interface Listener {
        void onPeers(List<Peer> peers);

        void onProblem(String message);
    }

    private final Source source;
    private final Listener listener;
    private final Duration interval;
    private final Duration firstRetry;
    private final Duration longestRetry;
    private final Semaphore now = new Semaphore(0);

    public PeerRefresher(Source source, Listener listener, Duration interval, Duration firstRetry,
                         Duration longestRetry) {
        this.source = source;
        this.listener = listener;
        this.interval = interval;
        this.firstRetry = firstRetry;
        this.longestRetry = longestRetry;
    }

    /** Fetch again without waiting, for example with a new login. Any thread. */
    public void refreshNow() {
        now.release();
    }

    @Override
    public void run() {
        boolean loaded = false;
        Duration retry = firstRetry;
        try {
            while (!Thread.currentThread().isInterrupted()) {
                Duration wait;
                try {
                    listener.onPeers(source.fetch());
                    loaded = true;
                    retry = firstRetry;
                    wait = interval;
                } catch (PeerList.RefusedException e) {
                    System.err.println("softphone: " + e.getMessage());
                    listener.onProblem(REFUSED);
                    wait = longestRetry;
                } catch (IOException e) {
                    System.err.println("softphone: " + e.getMessage());
                    listener.onProblem(loaded ? CANNOT_REFRESH : CANNOT_LOAD);
                    wait = retry;
                    retry = retry.multipliedBy(2);
                    if (retry.compareTo(longestRetry) > 0) {
                        retry = longestRetry;
                    }
                }
                if (now.tryAcquire(wait.toMillis(), TimeUnit.MILLISECONDS)) {
                    now.drainPermits();
                    retry = firstRetry;
                }
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }
}

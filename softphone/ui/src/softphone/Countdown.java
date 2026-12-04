package softphone;

/** Seconds until the earlier value is used, unless the user does something. */
public final class Countdown {
    private int left;

    public Countdown(int seconds) {
        left = Math.max(0, seconds);
    }

    public boolean running() {
        return left > 0;
    }

    public int left() {
        return left;
    }

    /** One second has passed. True just once, when the time runs out. */
    public boolean tick() {
        return left > 0 && --left == 0;
    }

    /** The user is there: never expire. */
    public void stop() {
        left = 0;
    }
}

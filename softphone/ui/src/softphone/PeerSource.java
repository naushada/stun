package softphone;

import java.io.IOException;
import java.net.URI;
import java.time.Duration;
import java.util.List;

/**
 * Where the peer list comes from: the configured address and login, or, once
 * the device is enrolled, its own list and login (softphone/ENROLLMENT.md).
 * use() may be called from another thread than fetch().
 */
public final class PeerSource implements PeerRefresher.Source {
    private final URI url;                 // null = none configured
    private final PeerList.Login login;
    private final String self;
    private final URI server;              // enrolment server; null = no enrolment
    private final String serial;
    private final Duration timeout;
    private volatile PeerList.Login device;  // null = not enrolled

    public PeerSource(URI url, PeerList.Login login, String self, URI server, String serial,
                      Duration timeout) {
        this.url = url;
        this.login = login;
        this.self = self;
        this.server = server;
        this.serial = serial;
        this.timeout = timeout;
    }

    /** The device's list password. True if the next fetch() will differ. */
    public boolean use(String listPassword) {
        if (server == null) {
            return false;
        }
        PeerList.Login next = new PeerList.Login(serial, listPassword);
        boolean changed = !next.equals(device);
        device = next;
        return changed;
    }

    /** False while a new device has no list to fetch yet. */
    boolean ready() {
        return device != null || url != null;
    }

    @Override
    public List<Peer> fetch() throws IOException, InterruptedException {
        PeerList.Login mine = device;
        if (mine != null) {
            // its own entry, by user name: the serial is nobody else's
            return PeerList.fetch(server.resolve("/device/peers.txt"), timeout, mine).stream()
                    .filter(p -> !p.uri().startsWith("sip:" + serial + "@"))
                    .toList();
        }
        if (url == null) {
            return List.of();
        }
        return PeerList.without(PeerList.fetch(url, timeout, login), self);
    }
}

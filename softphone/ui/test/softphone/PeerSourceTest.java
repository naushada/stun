package softphone;

import com.sun.net.httpserver.HttpServer;

import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.URI;
import java.nio.charset.StandardCharsets;
import java.time.Duration;
import java.util.ArrayList;
import java.util.Base64;
import java.util.List;

public final class PeerSourceTest {
    private static int failures = 0;

    private static void check(boolean ok, String what) {
        if (!ok) {
            System.out.println("FAIL " + what);
            failures++;
        }
    }

    private static final String SERIAL = "10000000a1b2c3d4";
    private static final List<String> requests = new ArrayList<>();

    private static List<String> names(List<Peer> peers) {
        return peers.stream().map(Peer::name).toList();
    }

    private static String last() {
        return requests.get(requests.size() - 1);
    }

    private static String basic(String pair) {
        return "Basic " + Base64.getEncoder().encodeToString(pair.getBytes(StandardCharsets.UTF_8));
    }

    public static void main(String[] args) throws Exception {
        HttpServer server = HttpServer.create(new InetSocketAddress(InetAddress.getByName("127.0.0.1"), 0), 0);
        server.createContext("/", exchange -> {
            requests.add(exchange.getRequestURI().getPath() + " "
                    + exchange.getRequestHeaders().getFirst("Authorization"));
            byte[] body = ("sip:" + SERIAL + "@h:5080 Me\nsip:alice@h:5080 Alice\n"
                    + "sip:ffff0000ffff0000@h:5080 Hall\n").getBytes(StandardCharsets.UTF_8);
            exchange.sendResponseHeaders(200, body.length);
            exchange.getResponseBody().write(body);
            exchange.close();
        });
        server.start();
        URI base = URI.create("http://127.0.0.1:" + server.getAddress().getPort());
        Duration timeout = Duration.ofSeconds(2);
        PeerList.Login shared = new PeerList.Login("softphone", "sharedpw");

        // not enrolled: the settings from the environment, as before
        PeerSource source = new PeerSource(base.resolve("/peers.txt"), shared, "sip:alice@h",
                base, SERIAL, timeout);
        check(names(source.fetch()).equals(List.of("Me", "Hall")), "own address from the settings");
        check(last().equals("/peers.txt " + basic("softphone:sharedpw")), last());

        // enrolled: its own list and login, itself left out by serial
        check(source.use("listPass456"), "changed");
        check(names(source.fetch()).equals(List.of("Alice", "Hall")), "itself left out");
        check(last().equals("/device/peers.txt " + basic(SERIAL + ":listPass456")), last());
        check(!source.use("listPass456"), "same again");
        check(source.use("newPass789"), "enrolled again");
        source.fetch();
        check(last().equals("/device/peers.txt " + basic(SERIAL + ":newPass789")), last());

        // a new device: nothing to fetch until it is enrolled
        int before = requests.size();
        source = new PeerSource(null, null, null, base, SERIAL, timeout);
        check(source.fetch().isEmpty() && requests.size() == before, "nothing yet");
        source.use("listPass456");
        check(source.fetch().size() == 2, "then its list");

        // without enrolment a login password is simply ignored
        source = new PeerSource(base.resolve("/peers.txt"), null, null, null, null, timeout);
        check(!source.use("listPass456"), "no enrolment here");
        check(source.fetch().size() == 3 && last().equals("/peers.txt null"), last());

        server.stop(0);
        if (failures > 0) System.exit(1);
        System.out.println("PeerSource: all tests passed");
    }
}

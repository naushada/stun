package softphone;

import java.nio.charset.StandardCharsets;
import java.util.HexFormat;
import java.util.List;
import java.util.Optional;

public final class WifiFlowTest {
    private static int failures = 0;

    private static void check(boolean ok, String what) {
        if (!ok) {
            System.out.println("FAIL " + what);
            failures++;
        }
    }

    private static String hex(String s) {
        return HexFormat.of().formatHex(s.getBytes(StandardCharsets.UTF_8));
    }

    private static final String HOME = hex("home");
    private static final String CAFE = hex("cafe");

    private static List<String> labels(WifiFlow f) {
        return f.view().items().stream().map(Peer::name).toList();
    }

    private static WifiFlow listed(boolean saved) {
        WifiFlow f = new WifiFlow();
        if (!saved) {
            f.event("NEED_NETWORK");
        }
        f.event("NETWORK " + HOME + " -40 secured");
        f.event("NETWORK " + CAFE + " -60 open");
        f.event("SCAN_END");
        return f;
    }

    private static void kind(WifiFlow f, WifiFlow.Kind want, String what) {
        check(f.view().kind() == want, what + ": " + f.view());
    }

    public static void main(String[] args) {
        WifiFlow f = new WifiFlow();
        kind(f, WifiFlow.Kind.WAITING, "starts scanning");

        // saved network: it is first, and the countdown uses it
        f = listed(true);
        kind(f, WifiFlow.Kind.LIST, "list");
        check(labels(f).equals(List.of("Saved network", "home", "cafe (open)", "Scan again", "Skip Wi-Fi")),
                "items " + labels(f));
        check(f.view().seconds() == 15, "countdown");
        check(f.expired().equals(Optional.of("USE_SAVED")), "expiry");
        kind(f, WifiFlow.Kind.WAITING, "connecting");
        f.event("CONNECTED");
        kind(f, WifiFlow.Kind.DONE, "connected");

        // nothing saved: no countdown, a password is asked
        f = listed(false);
        check(f.view().seconds() == 0 && !labels(f).contains("Saved network"), "nothing saved");
        check(f.choose(HOME).isEmpty(), "password first");
        kind(f, WifiFlow.Kind.PASSWORD, "password");
        check(f.view().title().equals("Password for home"), f.view().title());
        check(f.password(Optional.of("short")).isEmpty(), "too short");
        check(f.view().title().startsWith("8 to 63 characters"), f.view().title());
        check(f.password(Optional.of("p ss word")).equals(Optional.of("CONNECT " + HOME + " p ss word")), "connect");
        f.event("FAILED wrong password");
        kind(f, WifiFlow.Kind.LIST, "back to the list");
        check(f.view().title().equals("Could not connect: wrong password"), f.view().title());

        // an empty password goes back; an open network needs none
        f.choose(HOME);
        check(f.password(Optional.empty()).isEmpty(), "back");
        kind(f, WifiFlow.Kind.LIST, "list again");
        check(f.choose(CAFE).equals(Optional.of("CONNECT " + CAFE)), "open network");

        // the saved network fails: the countdown tries it again
        f = listed(true);
        f.choose("keep");
        f.event("FAILED timeout");
        check(f.view().seconds() == 15, "retries unattended");
        f.event("NEED_NETWORK");
        check(f.view().seconds() == 0, "nothing saved after all");

        // scan again, and skip
        f = listed(true);
        check(f.choose("scan").equals(Optional.of("SCAN")), "scan");
        f.event("SCAN_END");
        check(labels(f).equals(List.of("Saved network", "Scan again", "Skip Wi-Fi")), "fresh list " + labels(f));
        check(f.choose("skip").isEmpty(), "nothing to send");
        kind(f, WifiFlow.Kind.DONE, "skipped");

        // odd names and lines
        f = new WifiFlow();
        f.event("NETWORK " + hex("a\nb") + " -1 open");
        f.event("NETWORK zz -1 open");
        f.event("NETWORK 61 -1");
        f.event("garbage");
        f.event("SCAN_END");
        check(labels(f).get(1).equals("a·b (open)") && labels(f).size() == 4, "names " + labels(f));

        // no Wi-Fi here: carry on without it
        f = new WifiFlow();
        f.event("ERROR no wifi service");
        kind(f, WifiFlow.Kind.DONE, "no service");
        f = new WifiFlow();
        f.closed();
        kind(f, WifiFlow.Kind.DONE, "helper gone");
        f = listed(true);
        f.event("ERROR cannot save the network");
        kind(f, WifiFlow.Kind.LIST, "other errors change nothing");

        if (failures > 0) System.exit(1);
        System.out.println("WifiFlow: all tests passed");
    }
}

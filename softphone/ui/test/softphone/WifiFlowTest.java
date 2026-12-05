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

    // enrolled devices: the saved network without a question
    private static void savedFirst() {
        check(new WifiFlow().start().equals("SCAN"), "asks by default");
        WifiFlow f = WifiFlow.savedFirst();
        check(f.start().equals("USE_SAVED"), "uses the saved network");
        kind(f, WifiFlow.Kind.AUTO, "no list");
        check(f.event("CONNECTED").isEmpty(), "nothing more");
        kind(f, WifiFlow.Kind.DONE, "straight on");

        // nothing saved (the helper says so at its start and again as the answer)
        f = WifiFlow.savedFirst();
        check(f.event("NEED_NETWORK").equals(Optional.of("SCAN")), "scans");
        check(f.event("NEED_NETWORK").isEmpty(), "once");
        f.event("NETWORK " + HOME + " -40 secured");
        f.event("SCAN_END");
        kind(f, WifiFlow.Kind.LIST, "list");
        check(!labels(f).contains("Saved network"), "none offered " + labels(f));

        // it fails: the list says why, and retries by its countdown
        f = WifiFlow.savedFirst();
        check(f.event("FAILED timeout").equals(Optional.of("SCAN")), "scans after failing");
        f.event("SCAN_END");
        check(f.view().title().equals("Could not connect: timeout") && f.view().seconds() == 15, "" + f.view());
        check(f.expired().equals(Optional.of("USE_SAVED")), "retry");
        check(f.event("FAILED timeout").isEmpty(), "from the list as before");
        kind(f, WifiFlow.Kind.LIST, "list again");

        // a press: the list, after the attempt
        f = WifiFlow.savedFirst();
        f.interrupt();
        kind(f, WifiFlow.Kind.WAITING, "noted");
        check(f.event("CONNECTED").equals(Optional.of("SCAN")), "then scans");
        f.event("SCAN_END");
        kind(f, WifiFlow.Kind.LIST, "list after a press");
        f.choose("keep");
        f.event("CONNECTED");
        kind(f, WifiFlow.Kind.DONE, "kept");

        f = WifiFlow.savedFirst();
        f.event("ERROR no wifi service");
        kind(f, WifiFlow.Kind.DONE, "no Wi-Fi here");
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

        savedFirst();

        if (failures > 0) System.exit(1);
        System.out.println("WifiFlow: all tests passed");
    }
}

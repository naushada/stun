package softphone;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HexFormat;
import java.util.List;
import java.util.Optional;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The Wi-Fi screen's steps, fed with wifi-helper's lines and answering with its
 * commands. No screen code here; use from one thread.
 */
public final class WifiFlow {
    public enum Kind { WAITING, LIST, PASSWORD, DONE }

    /** @param seconds LIST only: before the saved network is used; 0 = no countdown */
    public record View(Kind kind, String title, List<Peer> items, int seconds) {
    }

    private static final String KEEP = "keep";
    private static final String SCAN = "scan";
    private static final String SKIP = "skip";
    private static final Pattern NETWORK =
            Pattern.compile("NETWORK ((?:[0-9a-f]{2}){1,32}) -?[0-9]+ (open|secured)");

    private record Found(String ssid, String name, boolean open) {
    }

    private final List<Found> found = new ArrayList<>();
    private Kind kind = Kind.WAITING;
    private String title = "Looking for Wi-Fi networks";
    private boolean saved = true;  // until the helper says otherwise
    private Found chosen;

    public View view() {
        List<Peer> items = new ArrayList<>();
        if (kind == Kind.LIST) {
            if (saved) {
                items.add(new Peer(KEEP, "Saved network"));
            }
            for (Found f : found) {
                items.add(new Peer(f.ssid(), f.open() ? f.name() + " (open)" : f.name()));
            }
            items.add(new Peer(SCAN, "Scan again"));
            items.add(new Peer(SKIP, "Skip Wi-Fi"));
        }
        return new View(kind, title, List.copyOf(items),
                kind == Kind.LIST && saved ? SetupFlow.WAIT_SECONDS : 0);
    }

    /** An item of the list was pressed. */
    public Optional<String> choose(String key) {
        if (kind != Kind.LIST) {
            return Optional.empty();
        }
        switch (key) {
            case KEEP -> {
                return connecting("USE_SAVED", "the saved network");
            }
            case SCAN -> {
                found.clear();
                waiting("Looking for Wi-Fi networks");
                return Optional.of("SCAN");
            }
            case SKIP -> done();
            default -> {
                for (Found f : found) {
                    if (f.ssid().equals(key)) {
                        chosen = f;
                        if (f.open()) {
                            return connecting("CONNECT " + f.ssid(), f.name());
                        }
                        kind = Kind.PASSWORD;
                        title = "Password for " + f.name();
                    }
                }
            }
        }
        return Optional.empty();
    }

    /** The password screen's answer: empty goes back to the list. */
    public Optional<String> password(Optional<String> entered) {
        if (kind != Kind.PASSWORD) {
            return Optional.empty();
        }
        if (entered.isEmpty()) {
            list("Choose a Wi-Fi network");
            return Optional.empty();
        }
        String p = entered.get();
        // what WPA accepts: 8 to 63 characters, or a 64-digit key
        if (p.length() < 8 || p.length() == 64 && !p.matches("[0-9a-fA-F]+")) {
            title = "8 to 63 characters. Password for " + chosen.name();
            return Optional.empty();
        }
        return connecting("CONNECT " + chosen.ssid() + " " + p, chosen.name());
    }

    /** The list's countdown ran out. */
    public Optional<String> expired() {
        return choose(KEEP);
    }

    public void event(String line) {
        if (kind == Kind.DONE) {
            return;
        }
        Matcher network = NETWORK.matcher(line);
        if (network.matches()) {
            byte[] bytes = HexFormat.of().parseHex(network.group(1));
            String name = new String(bytes, StandardCharsets.UTF_8).replaceAll("\\p{Cc}", "·");
            found.add(new Found(network.group(1), name, network.group(2).equals("open")));
        } else if (line.equals("NEED_NETWORK")) {
            saved = false;
        } else if (line.equals("SCAN_END")) {
            list("Choose a Wi-Fi network");
        } else if (line.equals("CONNECTED")) {
            done();
        } else if (line.startsWith("FAILED ")) {
            list("Could not connect: " + line.substring(7));
        } else if (line.equals("ERROR no wifi service")) {
            done();
        }
    }

    /** The helper has gone: carry on without it. */
    public void closed() {
        done();
    }

    private Optional<String> connecting(String command, String name) {
        waiting("Connecting to " + name);
        return Optional.of(command);
    }

    private void waiting(String text) {
        kind = Kind.WAITING;
        title = text;
    }

    private void list(String text) {
        kind = Kind.LIST;
        title = text;
    }

    private void done() {
        kind = Kind.DONE;
        title = "";
    }
}

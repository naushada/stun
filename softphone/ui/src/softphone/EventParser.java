package softphone;

import java.util.Optional;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Parses the SIP client's event lines. Anything not in the protocol is rejected. */
public final class EventParser {
    private static final Pattern FAILED = Pattern.compile("REGISTER_FAILED ([0-9]{1,4})");
    private static final Pattern WITH_TEXT = Pattern.compile("(ENDED|ERROR|DEVICE) (.+)", Pattern.DOTALL);

    private EventParser() {
    }

    /** One line without its newline. */
    public static Optional<Event> parse(String line) {
        switch (line) {
            case "REGISTERED", "RINGING", "CONNECTED", "NEED_ACCOUNT":
                return Optional.of(new Event(Event.Type.valueOf(line), 0, ""));
            default:
        }
        Matcher failed = FAILED.matcher(line);
        if (failed.matches()) {
            return Optional.of(new Event(Event.Type.REGISTER_FAILED, Integer.parseInt(failed.group(1)), ""));
        }
        Matcher text = WITH_TEXT.matcher(line);
        if (text.matches()) {
            return Optional.of(new Event(Event.Type.valueOf(text.group(1)), 0, text.group(2)));
        }
        return Optional.empty();
    }
}

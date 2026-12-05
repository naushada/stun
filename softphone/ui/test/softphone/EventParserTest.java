package softphone;

import java.util.Optional;

public final class EventParserTest {
    private static int failures = 0;

    private static void check(String line, Event want) {
        Optional<Event> got = EventParser.parse(line);
        Optional<Event> expected = Optional.ofNullable(want);
        if (!got.equals(expected)) {
            System.out.println("FAIL [" + line + "]: got " + got + ", want " + expected);
            failures++;
        }
    }

    private static Event event(Event.Type type) {
        return new Event(type, 0, "");
    }

    public static void main(String[] args) {
        check("REGISTERED", event(Event.Type.REGISTERED));
        check("RINGING", event(Event.Type.RINGING));
        check("NEED_ACCOUNT", event(Event.Type.NEED_ACCOUNT));
        check("NEED_ACCOUNT x", null);
        check("DEVICE abc - Front desk", new Event(Event.Type.DEVICE, 0, "abc - Front desk"));
        check("DEVICE", null);
        check("CONNECTED", event(Event.Type.CONNECTED));
        check("REGISTER_FAILED 503", new Event(Event.Type.REGISTER_FAILED, 503, ""));
        check("ENDED peer hung up", new Event(Event.Type.ENDED, 0, "peer hung up"));
        check("ENDED 486 Busy Here", new Event(Event.Type.ENDED, 0, "486 Busy Here"));
        check("ERROR no call", new Event(Event.Type.ERROR, 0, "no call"));
        check("ERROR  two  spaces ", new Event(Event.Type.ERROR, 0, " two  spaces "));

        for (String bad : new String[] {
                "", " ", "registered", "REGISTERED ", "REGISTERED x", " RINGING", "CONNECTED\r",
                "REGISTER_FAILED", "REGISTER_FAILED ", "REGISTER_FAILED x", "REGISTER_FAILED -1",
                "REGISTER_FAILED +503", "REGISTER_FAILED 503 x", "REGISTER_FAILED 99999999999",
                "REGISTER_FAILED ٥٠٣",
                "ENDED", "ENDED ", "ERROR", "ERROR ", "ENDEDx", "BYE"}) {
            check(bad, null);
        }

        if (failures > 0) System.exit(1);
        System.out.println("EventParser: all tests passed");
    }
}

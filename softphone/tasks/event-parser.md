STATUS: DONE (implemented and committed)

Write softphone/ui/src/softphone/EventParser.java (Java 25, no libraries):

    package softphone;
    public final class EventParser {
        public static java.util.Optional<Event> parse(String line)
    }

`line` is one line without its newline. Accept exactly these forms, with one
space after the keyword, and return Optional.empty() for anything else:
REGISTERED, RINGING, CONNECTED (nothing may follow);
REGISTER_FAILED <code> (1 to 4 ASCII digits only);
ENDED <text>, ERROR <text> (text is the whole rest of the line, not empty, not
trimmed). Unused record fields are 0 and "". Never throw for bad input.

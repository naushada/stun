package softphone;

import java.util.Optional;

public final class SetupFlowTest {
    private static int failures = 0;

    private static void check(boolean ok, String what) {
        if (!ok) {
            System.out.println("FAIL " + what);
            failures++;
        }
    }

    private static void asks(SetupFlow f, String title, boolean secret, int wait) {
        Optional<SetupFlow.Question> q = f.question();
        check(q.equals(Optional.of(new SetupFlow.Question(title, secret, wait))), "asks " + q + ", want " + title + " " + wait);
    }

    private static Optional<String> text(String s) {
        return Optional.of(s);
    }

    private static final Optional<String> KEEP = Optional.empty();

    private static Event event(Event.Type type, int code, String text) {
        return new Event(type, code, text);
    }

    private static final Event REGISTERED = event(Event.Type.REGISTERED, 0, "");
    private static final Event NEED = event(Event.Type.NEED_ACCOUNT, 0, "");
    private static final Event REFUSED = event(Event.Type.REGISTER_FAILED, 401, "");

    public static void main(String[] args) {
        // power on: ask, with the countdown; no answer keeps the saved login
        SetupFlow f = new SetupFlow();
        asks(f, "SIP username", false, 15);
        check(f.answer(KEEP).isEmpty(), "nothing to send");
        check(f.question().isEmpty(), "done");
        f.event(REFUSED);  // the saved one failing later does not reopen setup
        check(f.question().isEmpty(), "stays done");

        // a new login
        f = new SetupFlow();
        f.event(REGISTERED);  // the saved login works meanwhile: still asking
        asks(f, "SIP username", false, 15);
        check(f.answer(text("alice")).isEmpty(), "password next");
        asks(f, "Password for alice", true, 0);
        check(f.answer(text("p w")).equals(text("ACCOUNT alice p w")), "command");
        check(f.question().isEmpty() && f.waiting(), "waiting for the server");
        f.event(REGISTERED);
        check(f.question().isEmpty() && !f.waiting(), "accepted");
        f.event(NEED);  // cannot happen any more, but would need setup
        asks(f, "SIP username", false, 0);

        // refused: ask again, saying why, with a countdown as something is saved
        f = new SetupFlow();
        f.answer(text("alice"));
        f.answer(text("wrong"));
        f.event(REFUSED);
        asks(f, "Login refused (401). SIP username", false, 15);

        // nothing saved: no countdown, and an empty answer asks again
        f = new SetupFlow();
        f.event(NEED);
        asks(f, "SIP username", false, 0);
        check(f.answer(KEEP).isEmpty(), "nothing");
        asks(f, "SIP username", false, 0);
        f.answer(text("alice"));
        f.answer(KEEP);  // no password: start again
        asks(f, "SIP username", false, 0);
        f.answer(text("alice"));
        f.answer(text("wrong"));
        f.event(REFUSED);
        f.event(NEED);
        asks(f, "Login refused (401). SIP username", false, 0);

        // NEED_ACCOUNT while already typing a password does not lose the place
        f = new SetupFlow();
        f.answer(text("alice"));
        f.event(NEED);
        asks(f, "Password for alice", true, 0);

        // a username the protocol cannot carry
        for (String bad : new String[] {"a b", "a@h", "x".repeat(65)}) {
            f = new SetupFlow();
            f.answer(text(bad));
            asks(f, "Letters, digits . _ + - only. SIP username", false, 0);
        }

        // with something saved, an empty password keeps it all
        f = new SetupFlow();
        f.answer(text("alice"));
        check(f.answer(KEEP).isEmpty() && f.question().isEmpty(), "kept");

        // the client could not even try
        f = new SetupFlow();
        f.answer(text("alice"));
        f.answer(text("pw"));
        f.event(event(Event.Type.ERROR, 0, "no account file configured"));
        check(f.question().isEmpty() && !f.waiting(), "give up, show the main screen");

        // the client has gone
        f = new SetupFlow();
        f.clientGone();
        check(f.question().isEmpty(), "nothing to set up");

        if (failures > 0) System.exit(1);
        System.out.println("SetupFlow: all tests passed");
    }
}

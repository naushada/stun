package softphone;

import java.time.Duration;
import java.util.List;

public final class EnrolFlowTest {
    private static int failures = 0;

    private static void check(boolean ok, String what) {
        if (!ok) {
            System.out.println("FAIL " + what);
            failures++;
        }
    }

    private static final String CODE = "kmwfzrtqbn";
    private static final String SERIAL = "10000000a1b2c3d4";
    private static final Enrolment.Enrolled LOGINS =
            new Enrolment.Enrolled("Front desk", SERIAL, "sipPass123", SERIAL, "listPass456");
    private static final String ENROL = "ENROL " + SERIAL + " sipPass123 listPass456 Front desk";

    private static Event event(String line) {
        return EventParser.parse(line).orElseThrow();
    }

    private static Duration s(long seconds) {
        return Duration.ofSeconds(seconds);
    }

    private static void is(EnrolFlow f, EnrolFlow.Status status, String what) {
        check(f.status() == status, what + ": " + f.status() + " " + f.message());
    }

    private static void gives(List<EnrolFlow.Step> got, EnrolFlow.Step... want) {
        check(got.equals(List.of(want)), "steps " + got + " want " + List.of(want));
    }

    private static EnrolFlow newDevice() {
        EnrolFlow f = new EnrolFlow();
        is(f, EnrolFlow.Status.CHECKING, "at start");
        gives(f.event(event("NEED_ACCOUNT")));
        is(f, EnrolFlow.Status.NEED_CODE, "nothing saved");
        return f;
    }

    private static EnrolFlow registering() {
        EnrolFlow f = newDevice();
        f.code(CODE);
        gives(f.enrolResult(LOGINS), new EnrolFlow.Send(s(0), ENROL));
        return f;
    }

    private static void firstTime() {
        EnrolFlow f = newDevice();
        gives(f.code("bad"));
        is(f, EnrolFlow.Status.NEED_CODE, "form checked");
        gives(f.code(CODE), new EnrolFlow.Enrol(s(0), CODE));
        is(f, EnrolFlow.Status.WORKING, "asking");
        gives(f.code(CODE));  // already busy
        gives(f.enrolResult(LOGINS), new EnrolFlow.Send(s(0), ENROL));
        gives(f.event(event("REGISTERED")));
        gives(f.event(event("DEVICE listPass456 sipPass123 Front desk")),
                new EnrolFlow.Confirm(s(0), "sipPass123"));
        check(f.name().equals("Front desk") && f.listPassword().equals("listPass456"), "kept");
        gives(f.confirmResult(new Enrolment.Confirmed()), new EnrolFlow.Send(s(0), "CONFIRMED"));
        is(f, EnrolFlow.Status.ENROLLED, "done");
        gives(f.event(event("DEVICE listPass456 - Front desk")));
        is(f, EnrolFlow.Status.ENROLLED, "still done");
    }

    private static void server() {
        EnrolFlow f = newDevice();
        f.code(CODE);
        gives(f.enrolResult(new Enrolment.Failed("no answer")), new EnrolFlow.Enrol(s(5), CODE));
        check(f.message().contains("no answer"), "says why " + f.message());
        gives(f.enrolResult(new Enrolment.Failed("x")), new EnrolFlow.Enrol(s(10), CODE));
        for (int i = 0; i < 10; i++) {
            f.enrolResult(new Enrolment.Failed("x"));
        }
        gives(f.enrolResult(new Enrolment.Failed("x")), new EnrolFlow.Enrol(s(300), CODE));
        gives(f.enrolResult(new Enrolment.Wait(s(900))), new EnrolFlow.Enrol(s(900), CODE));
        gives(f.enrolResult(new Enrolment.Refused()));
        is(f, EnrolFlow.Status.NEED_CODE, "refused");
        check(f.message().contains("not accepted"), f.message());
        gives(f.enrolResult(LOGINS));  // nothing is outstanding any more
        // a fresh code starts with short waits again
        f.code(CODE);
        gives(f.enrolResult(new Enrolment.Failed("x")), new EnrolFlow.Enrol(s(5), CODE));
    }

    private static void registrationFails() {
        EnrolFlow f = registering();
        gives(f.event(event("NEED_ACCOUNT")));
        gives(f.event(event("REGISTER_FAILED 408")), new EnrolFlow.Send(s(5), ENROL));
        gives(f.event(event("REGISTER_FAILED 408")));  // the old account's: one resend is due
        gives(f.event(event("NEED_ACCOUNT")));
        f.sent(ENROL);
        gives(f.event(event("REGISTER_FAILED 401")), new EnrolFlow.Send(s(10), ENROL));
        f.sent(ENROL);
        gives(f.event(event("ERROR cannot save the account")), new EnrolFlow.Send(s(20), ENROL));
        is(f, EnrolFlow.Status.WORKING, "keeps trying");
    }

    private static void restarts() {
        // power failed before the server was told
        EnrolFlow f = new EnrolFlow();
        gives(f.event(event("DEVICE listPass456 sipPass123 Front desk")),
                new EnrolFlow.Confirm(s(0), "sipPass123"));
        gives(f.event(event("REGISTERED")));
        gives(f.confirmResult(new Enrolment.Failed("x")), new EnrolFlow.Confirm(s(5), "sipPass123"));
        gives(f.confirmResult(new Enrolment.Wait(s(60))), new EnrolFlow.Confirm(s(60), "sipPass123"));
        gives(f.confirmResult(new Enrolment.Refused()));
        is(f, EnrolFlow.Status.NEED_CODE, "revoked meanwhile");

        // an ordinary start
        f = new EnrolFlow();
        gives(f.event(event("DEVICE listPass456 - Front desk")));
        is(f, EnrolFlow.Status.ENROLLED, "enrolled");
        gives(f.event(event("REGISTER_FAILED 503")));
        is(f, EnrolFlow.Status.ENROLLED, "a server problem asks nothing");
        gives(f.event(event("REGISTER_FAILED 401")));
        is(f, EnrolFlow.Status.NEED_CODE, "login refused");
        f.event(event("REGISTERED"));
        is(f, EnrolFlow.Status.ENROLLED, "it was passing");
        f.event(event("REGISTER_FAILED 403"));
        gives(f.code(CODE), new EnrolFlow.Enrol(s(0), CODE));

        // an account set by hand: not a device, so ask
        for (String first : new String[] {"REGISTERED", "REGISTER_FAILED 408"}) {
            f = new EnrolFlow();
            f.event(event(first));
            is(f, EnrolFlow.Status.NEED_CODE, "no device after " + first);
            f.event(event("REGISTERED"));
            is(f, EnrolFlow.Status.NEED_CODE, "stays");
        }
    }

    private static void secrets() {
        String shown = "" + new EnrolFlow.Enrol(s(0), CODE) + new EnrolFlow.Confirm(s(0), "sipPass123")
                + new EnrolFlow.Send(s(0), ENROL) + event("DEVICE listPass456 sipPass123 Front desk");
        for (String secret : new String[] {CODE, "sipPass123", "listPass456"}) {
            check(!shown.contains(secret), "hidden: " + shown);
        }
        EnrolFlow f = new EnrolFlow();
        gives(f.event(event("DEVICE nonsense")));
        is(f, EnrolFlow.Status.CHECKING, "unreadable line ignored");
    }

    public static void main(String[] args) {
        firstTime();
        server();
        registrationFails();
        restarts();
        secrets();
        if (failures > 0) System.exit(1);
        System.out.println("EnrolFlow: all tests passed");
    }
}

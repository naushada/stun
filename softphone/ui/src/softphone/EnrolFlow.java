package softphone;

import java.time.Duration;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Enrolling a device: code, server, SIP client, confirmation
 * (softphone/ENROLLMENT.md). No I/O and no screen: it is told what happened and
 * answers with what to do next. Use from one thread.
 */
public final class EnrolFlow {
    public enum Status { CHECKING, NEED_CODE, WORKING, ENROLLED }

    /** Something to do after a delay. Never printed with its secret. */
    public sealed interface Step {
        Duration delay();
    }

    /** Ask the server for logins; give the answer to enrolResult(). */
    public record Enrol(Duration delay, String code) implements Step {
        @Override
        public String toString() {
            return "Enrol after " + delay;
        }
    }

    /** Tell the server they are saved; give the answer to confirmResult(). */
    public record Confirm(Duration delay, String sipPassword) implements Step {
        @Override
        public String toString() {
            return "Confirm after " + delay;
        }
    }

    /** Send a line to the SIP client, then call sent(). */
    public record Send(Duration delay, String line) implements Step {
        @Override
        public String toString() {
            return "Send " + line.split(" ", 2)[0] + " after " + delay;
        }
    }

    private static final Duration FIRST_RETRY = Duration.ofSeconds(5);
    private static final Duration LONGEST_RETRY = Duration.ofMinutes(5);
    private static final Pattern DEVICE =
            Pattern.compile("([a-zA-Z0-9]{8,64}) (-|[a-zA-Z0-9]{8,64}) (.+)");

    // where WORKING has got to
    private enum Phase { NONE, ENROLLING, REGISTERING, CONFIRMING }

    private Status status = Status.CHECKING;
    private Phase phase = Phase.NONE;
    private String message = "";
    private String name = "";
    private String listPassword = "";
    private String code = "";              // memory only
    private Enrolment.Enrolled logins;     // memory only
    private String sipPassword = "";
    private Duration retry = Duration.ZERO;
    private boolean resendDue = false;
    private boolean refusedLogin = false;  // NEED_CODE only because of a 401/403

    public Status status() {
        return status;
    }

    /** The logins are saved, though the server may not have been told yet. */
    public boolean usable() {
        return status == Status.ENROLLED || phase == Phase.CONFIRMING;
    }

    /** Why, for the screen; may be empty. */
    public String message() {
        return message;
    }

    public String name() {
        return name;
    }

    public String listPassword() {
        return listPassword;
    }

    /** The user typed a code. Only taken while one is asked for. */
    public List<Step> code(String entered) {
        if (status != Status.NEED_CODE) {
            return List.of();
        }
        if (!Enrolment.validCode(entered)) {
            message = "A code is 10 letters, without i, l or o";
            return List.of();
        }
        code = entered;
        enter(Phase.ENROLLING);
        return List.of(new Enrol(Duration.ZERO, code));
    }

    public List<Step> enrolResult(Enrolment.Result result) {
        if (phase != Phase.ENROLLING) {
            return List.of();
        }
        if (result instanceof Enrolment.Enrolled enrolled) {
            logins = enrolled;
            code = "";
            enter(Phase.REGISTERING);
            return List.of(new Send(Duration.ZERO, enrolLine()));
        }
        if (result instanceof Enrolment.Refused) {
            needCode("Code not accepted");
            return List.of();
        }
        return List.of(new Enrol(waitFor(result), code));
    }

    public List<Step> confirmResult(Enrolment.Result result) {
        if (phase != Phase.CONFIRMING) {
            return List.of();
        }
        if (result instanceof Enrolment.Confirmed) {
            enrolled();
            return List.of(new Send(Duration.ZERO, "CONFIRMED"));
        }
        if (result instanceof Enrolment.Refused) {
            needCode("This device has been reset");
            return List.of();
        }
        return List.of(new Confirm(waitFor(result), sipPassword));
    }

    /** A Send step has been carried out. */
    public void sent(String line) {
        if (line.startsWith("ENROL ")) {
            resendDue = false;
        }
    }

    public List<Step> event(Event event) {
        switch (event.type()) {
            case DEVICE -> {
                return device(event.text());
            }
            case NEED_ACCOUNT -> {
                if (status == Status.CHECKING || status == Status.ENROLLED) {
                    needCode("");
                }
            }
            case REGISTERED -> {
                if (status == Status.CHECKING) {
                    needCode("");  // a login, but no device saved with it
                } else if (status == Status.NEED_CODE && refusedLogin) {
                    enrolled();
                }
            }
            case REGISTER_FAILED -> {
                if (phase == Phase.REGISTERING) {
                    return resend("registration failed (" + event.code() + ")");
                }
                if (status == Status.CHECKING) {
                    needCode("");
                } else if (status == Status.ENROLLED && (event.code() == 401 || event.code() == 403)) {
                    needCode("Login refused");
                    refusedLogin = true;
                }
            }
            case ERROR -> {
                if (phase == Phase.REGISTERING) {
                    return resend(event.text());
                }
            }
            case RINGING, CONNECTED, ENDED -> {
            }
        }
        return List.of();
    }

    private List<Step> device(String text) {
        Matcher m = DEVICE.matcher(text);
        if (!m.matches()) {
            return List.of();
        }
        listPassword = m.group(1);
        name = m.group(3);
        logins = null;
        if (m.group(2).equals("-")) {
            enrolled();
            return List.of();
        }
        boolean confirming = phase == Phase.CONFIRMING && sipPassword.equals(m.group(2));
        sipPassword = m.group(2);
        enter(Phase.CONFIRMING);
        return confirming ? List.of() : List.of(new Confirm(Duration.ZERO, sipPassword));
    }

    // one resend at a time: the client may report more than one failure
    private List<Step> resend(String why) {
        if (resendDue) {
            return List.of();
        }
        resendDue = true;
        Duration delay = backOff();
        message = "Trying again: " + why;
        return List.of(new Send(delay, enrolLine()));
    }

    private String enrolLine() {
        return "ENROL " + logins.sipUser() + " " + logins.sipPassword() + " " + logins.listPassword()
                + " " + logins.name();
    }

    private Duration waitFor(Enrolment.Result result) {
        if (result instanceof Enrolment.Wait wait) {
            message = "The server asks to wait";
            return wait.time();
        }
        message = "Trying again: " + (result instanceof Enrolment.Failed f ? f.reason() : "no answer");
        return backOff();
    }

    private Duration backOff() {
        retry = retry.isZero() ? FIRST_RETRY : retry.multipliedBy(2);
        if (retry.compareTo(LONGEST_RETRY) > 0) {
            retry = LONGEST_RETRY;
        }
        return retry;
    }

    private void enter(Phase next) {
        status = Status.WORKING;
        phase = next;
        message = "";
        retry = Duration.ZERO;
        resendDue = false;
        refusedLogin = false;
    }

    private void needCode(String why) {
        enter(Phase.NONE);
        status = Status.NEED_CODE;
        message = why;
        code = "";
        logins = null;
        sipPassword = "";
    }

    private void enrolled() {
        enter(Phase.NONE);
        status = Status.ENROLLED;
        logins = null;
        sipPassword = "";
    }
}

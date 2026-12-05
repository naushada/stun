package softphone;

import java.util.Optional;
import java.util.regex.Pattern;

/**
 * What to ask at power-on: SIP username, then password. Whatever is not entered
 * keeps the earlier value. No screen code here; use from one thread.
 */
public final class SetupFlow {
    /** @param seconds how long before the earlier value is used; 0 = no countdown */
    public record Question(String title, boolean secret, int seconds) {
    }

    public static final int WAIT_SECONDS = 15;
    private static final String USERNAME = "SIP username";
    private static final Pattern VALID_USER = Pattern.compile("[A-Za-z0-9._+-]{1,64}");

    private enum Step { USERNAME, PASSWORD, SENT, DONE }

    private Step step = Step.USERNAME;
    private boolean saved = true;  // until the client says otherwise
    private String problem = "";
    private String user = "";

    public Optional<Question> question() {
        return switch (step) {
            case USERNAME -> Optional.of(new Question(problem + USERNAME, false,
                    saved && !problem.startsWith("Letters") ? WAIT_SECONDS : 0));
            case PASSWORD -> Optional.of(new Question("Password for " + user, true, 0));
            case SENT, DONE -> Optional.empty();
        };
    }

    /** A login has been sent and not yet answered. */
    public boolean waiting() {
        return step == Step.SENT;
    }

    /** The answer to question(): empty = keep the earlier value. Returns a command to send. */
    public Optional<String> answer(Optional<String> entered) {
        if (step == Step.USERNAME) {
            if (entered.isEmpty()) {
                if (saved) {
                    step = Step.DONE;
                }
            } else if (VALID_USER.matcher(entered.get()).matches()) {
                user = entered.get();
                step = Step.PASSWORD;
            } else {
                problem = "Letters, digits . _ + - only. ";
            }
        } else if (step == Step.PASSWORD) {
            if (entered.isEmpty()) {
                problem = "";
                step = saved ? Step.DONE : Step.USERNAME;
            } else {
                step = Step.SENT;
                return Optional.of("ACCOUNT " + user + " " + entered.get());
            }
        }
        return Optional.empty();
    }

    public void event(Event event) {
        switch (event.type()) {
            case NEED_ACCOUNT -> {
                saved = false;
                if (step == Step.SENT || step == Step.DONE) {
                    problem = step == Step.DONE ? "" : problem;
                    step = Step.USERNAME;
                }
            }
            case REGISTERED -> {
                if (step == Step.SENT) {
                    saved = true;
                    step = Step.DONE;
                }
            }
            case REGISTER_FAILED -> {
                if (step == Step.SENT) {
                    problem = "Login refused (" + event.code() + "). ";
                    step = Step.USERNAME;
                }
            }
            case ERROR -> {
                if (step == Step.SENT) {
                    step = Step.DONE;  // the main screen shows the error
                }
            }
            case RINGING, CONNECTED, ENDED, DEVICE -> {
            }
        }
    }

    public void clientGone() {
        step = Step.DONE;
    }
}

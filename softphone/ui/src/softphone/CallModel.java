package softphone;

import java.util.Optional;
import java.util.regex.Pattern;

/**
 * The softphone's call state: what the buttons allow and what to show. It sends
 * nothing itself; call() and disconnect() return the command line to send.
 * Use from one thread.
 */
public final class CallModel {
    public enum State { IDLE, CALLING, RINGING, CONNECTED, ENDING }

    // "sip:" and at least one more character; no space or control character
    private static final Pattern URI = Pattern.compile("sip:[^\\x00-\\x20\\x7F]+");

    private State state = State.IDLE;
    private boolean registered = false;
    private boolean clientAlive = true;
    private String status = "Connecting";

    public State state() {
        return state;
    }

    public boolean canCall() {
        return clientAlive && registered && state == State.IDLE;
    }

    public boolean canDisconnect() {
        return state == State.CALLING || state == State.RINGING || state == State.CONNECTED;
    }

    public String status() {
        return status;
    }

    public Optional<String> call(String uri) {
        if (!canCall() || uri == null || !URI.matcher(uri).matches()) {
            return Optional.empty();
        }
        enter(State.CALLING, "Calling");
        return Optional.of("CALL " + uri);
    }

    public Optional<String> disconnect() {
        if (!canDisconnect()) {
            return Optional.empty();
        }
        enter(State.ENDING, "Ending");
        return Optional.of("HANGUP");
    }

    public void apply(Event event) {
        switch (event.type()) {
            case REGISTERED -> {
                registered = true;
                if (state == State.IDLE) {
                    status = "Ready";
                }
            }
            case REGISTER_FAILED -> {
                registered = false;
                status = "Registration failed (" + event.code() + ")";
            }
            case NEED_ACCOUNT -> {
                registered = false;
                status = "No SIP account";
            }
            case DEVICE -> {
            }
            case RINGING -> {
                if (state == State.CALLING) {
                    enter(State.RINGING, "Ringing");
                }
            }
            case CONNECTED -> {
                if (state == State.CALLING || state == State.RINGING) {
                    enter(State.CONNECTED, "Connected");
                }
            }
            case ENDED -> {
                if (state != State.IDLE) {
                    enter(State.IDLE, "Call ended: " + event.text());
                }
            }
            case ERROR -> {
                // The client sends no ENDED for a call it never started.
                if (event.text().equals("cannot set up the call")) {
                    state = State.IDLE;
                }
                status = "Error: " + event.text();
            }
        }
    }

    /** The SIP client process has exited: nothing more can be done. */
    public void clientGone() {
        clientAlive = false;
        enter(State.IDLE, "SIP client stopped");
    }

    private void enter(State next, String text) {
        state = next;
        status = text;
    }
}

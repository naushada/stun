package softphone;

import java.util.Optional;

public final class CallModelTest {
    private static int failures = 0;

    private static void check(boolean ok, String what) {
        if (!ok) {
            System.out.println("FAIL " + what);
            failures++;
        }
    }

    private static void state(CallModel m, CallModel.State state, boolean call, boolean disconnect,
                              String status, String when) {
        check(m.state() == state, when + ": state " + m.state() + ", want " + state);
        check(m.canCall() == call, when + ": canCall " + m.canCall());
        check(m.canDisconnect() == disconnect, when + ": canDisconnect " + m.canDisconnect());
        check(m.status().equals(status), when + ": status [" + m.status() + "], want [" + status + "]");
    }

    private static Event event(Event.Type type) {
        return new Event(type, 0, "");
    }

    private static CallModel registered() {
        CallModel m = new CallModel();
        m.apply(event(Event.Type.REGISTERED));
        return m;
    }

    public static void main(String[] args) {
        CallModel m = new CallModel();
        state(m, CallModel.State.IDLE, false, false, "Connecting", "start");
        check(m.call("sip:bob@h").isEmpty(), "no call before registration");
        check(m.disconnect().isEmpty(), "nothing to disconnect");

        m.apply(new Event(Event.Type.REGISTER_FAILED, 503, ""));
        state(m, CallModel.State.IDLE, false, false, "Registration failed (503)", "failed");

        m.apply(event(Event.Type.REGISTERED));
        state(m, CallModel.State.IDLE, true, false, "Ready", "registered");

        // an outgoing call from start to finish
        check(m.call("sip:bob@h").equals(Optional.of("CALL sip:bob@h")), "call command");
        state(m, CallModel.State.CALLING, false, true, "Calling", "calling");
        check(m.call("sip:carol@h").isEmpty(), "no second call");
        m.apply(event(Event.Type.RINGING));
        state(m, CallModel.State.RINGING, false, true, "Ringing", "ringing");
        m.apply(event(Event.Type.CONNECTED));
        state(m, CallModel.State.CONNECTED, false, true, "Connected", "connected");
        check(m.disconnect().equals(Optional.of("HANGUP")), "hangup command");
        state(m, CallModel.State.ENDING, false, false, "Ending", "ending");
        check(m.disconnect().isEmpty(), "hangup only once");
        m.apply(new Event(Event.Type.ENDED, 0, "hung up"));
        state(m, CallModel.State.IDLE, true, false, "Call ended: hung up", "ended");

        // refused or abandoned before it connected
        for (boolean rang : new boolean[] {false, true}) {
            m = registered();
            m.call("sip:bob@h");
            if (rang) m.apply(event(Event.Type.RINGING));
            m.apply(new Event(Event.Type.ENDED, 0, "486 Busy Here"));
            state(m, CallModel.State.IDLE, true, false, "Call ended: 486 Busy Here", "busy " + rang);
        }

        // answered or ringing after we gave up: stay ending until ENDED
        m = registered();
        m.call("sip:bob@h");
        m.disconnect();
        m.apply(event(Event.Type.RINGING));
        m.apply(event(Event.Type.CONNECTED));
        state(m, CallModel.State.ENDING, false, false, "Ending", "late events");

        // an event for no call changes nothing
        m = registered();
        m.apply(event(Event.Type.RINGING));
        m.apply(event(Event.Type.CONNECTED));
        state(m, CallModel.State.IDLE, true, false, "Ready", "stray events");

        // errors: shown, and the call carries on
        m = registered();
        m.call("sip:bob@h");
        m.apply(new Event(Event.Type.ERROR, 0, "unknown command"));
        state(m, CallModel.State.CALLING, false, true, "Error: unknown command", "error");
        // ...except when the client could not start the call at all
        m = registered();
        m.call("sip:bob@h");
        m.apply(new Event(Event.Type.ERROR, 0, "cannot set up the call"));
        state(m, CallModel.State.IDLE, true, false, "Error: cannot set up the call", "no setup");

        // losing registration does not end a call, but blocks the next one
        m = registered();
        m.call("sip:bob@h");
        m.apply(event(Event.Type.CONNECTED));
        m.apply(new Event(Event.Type.REGISTER_FAILED, 500, ""));
        state(m, CallModel.State.CONNECTED, false, true, "Registration failed (500)", "lost");
        m.apply(new Event(Event.Type.ENDED, 0, "peer hung up"));
        state(m, CallModel.State.IDLE, false, false, "Call ended: peer hung up", "ended lost");

        // a URI that would break the line protocol is never sent
        m = registered();
        for (String bad : new String[] {null, "", "bob", "sip:", "sip:a b", "sip:a\nQUIT"}) {
            check(m.call(bad).isEmpty(), "bad uri " + bad);
        }
        state(m, CallModel.State.IDLE, true, false, "Ready", "after bad uris");

        // no login saved yet
        m = registered();
        m.apply(event(Event.Type.NEED_ACCOUNT));
        state(m, CallModel.State.IDLE, false, false, "No SIP account", "no account");

        // the client process is gone
        m = registered();
        m.call("sip:bob@h");
        m.clientGone();
        state(m, CallModel.State.IDLE, false, false, "SIP client stopped", "gone");

        if (failures > 0) System.exit(1);
        System.out.println("CallModel: all tests passed");
    }
}

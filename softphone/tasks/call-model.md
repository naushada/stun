STATUS: DONE (implemented and committed)

Write softphone/ui/src/softphone/CallModel.java (Java 25, no libraries): the
softphone's call state, with no UI code and no I/O.

    package softphone;
    public final class CallModel {
        public enum State { IDLE, CALLING, RINGING, CONNECTED, ENDING }
        public State state();
        public boolean canCall();        // registered, client alive, and IDLE
        public boolean canDisconnect();  // CALLING, RINGING or CONNECTED
        public String status();          // text to show
        public java.util.Optional<String> call(String uri);  // command to send
        public java.util.Optional<String> disconnect();      // command to send
        public void apply(Event event);
        public void clientGone();
    }

Follow the test file exactly for the status texts and transitions. A uri is
valid if it starts with "sip:", has something after it, and holds no space or
control character.

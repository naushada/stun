package softphone;

/**
 * One event line from the SIP client (softphone/SPEC.md, section 4).
 *
 * @param type what happened
 * @param code the status code for REGISTER_FAILED, otherwise 0
 * @param text the text for ENDED, ERROR and DEVICE (which holds passwords),
 *             otherwise ""
 */
public record Event(Type type, int code, String text) {
    public enum Type { REGISTERED, REGISTER_FAILED, RINGING, CONNECTED, ENDED, ERROR, NEED_ACCOUNT, DEVICE }

    @Override
    public String toString() {
        return "Event[" + type + " " + code + " " + (type == Type.DEVICE ? "(hidden)" : text) + "]";
    }
}

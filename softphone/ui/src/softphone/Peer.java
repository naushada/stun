package softphone;

/** Someone who can be called: the SIP address and the name shown on the wheel. */
public record Peer(String uri, String name) {
}

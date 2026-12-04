package softphone;

import java.util.List;
import java.util.Optional;

/** Which peer the wheel points at. The ends stop: the wheel does not wrap. */
public final class WheelModel {
    private List<Peer> peers = List.of();
    private int index = 0;

    public void setPeers(List<Peer> next) {
        String chosen = selected().map(Peer::uri).orElse(null);
        peers = List.copyOf(next);
        // if the chosen one has gone, stay at the same place in the list
        index = Math.max(0, Math.min(index, peers.size() - 1));
        for (int i = 0; i < peers.size(); i++) {
            if (peers.get(i).uri().equals(chosen)) {
                index = i;
            }
        }
    }

    public void move(int steps) {
        index = (int) Math.max(0, Math.min((long) index + steps, peers.size() - 1L));
    }

    public Optional<Peer> selected() {
        return at(0);
    }

    /** The peer {@code offset} places below the selected one, if any. */
    public Optional<Peer> at(int offset) {
        int i = index + offset;
        return i >= 0 && i < peers.size() ? Optional.of(peers.get(i)) : Optional.empty();
    }
}

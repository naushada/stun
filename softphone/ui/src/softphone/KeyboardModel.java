package softphone;

import java.util.ArrayList;
import java.util.List;

/**
 * Text entry with a wheel: a strip of keys that goes round. Covers printable
 * ASCII in four sets, plus delete, Enter and the set switches.
 */
public final class KeyboardModel {
    public static final String DELETE = "⌫";
    public static final String ENTER = "Enter";
    public static final String SPACE = "space";

    public enum Kind { CHARACTER, DELETE, ENTER, SET }

    public record Key(Kind kind, String label) {
    }

    private static final String[] NAMES = {"abc", "ABC", "123", "#+="};
    private static final String[] SETS = {
        "abcdefghijklmnopqrstuvwxyz",
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ",
        "0123456789",
        " !\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~",
    };

    private final int limit;
    private final String only;  // null = all sets; else these keys, filled to the limit
    private final StringBuilder text = new StringBuilder();
    private List<Key> keys;
    private int set;
    private int index;
    private boolean done = false;

    /** @param limit the most characters that can be entered */
    public KeyboardModel(int limit) {
        this(limit, null);
    }

    private KeyboardModel(int limit, String only) {
        this.limit = limit;
        this.only = only;
        use(0);
    }

    /** For a code of exactly {@code length} of these characters: no other keys,
     *  and Enter does nothing until it is full. */
    public static KeyboardModel code(String characters, int length) {
        return new KeyboardModel(length, characters);
    }

    private void use(int next) {
        set = next;
        index = 0;
        keys = new ArrayList<>();
        for (char c : (only == null ? SETS[set] : only).toCharArray()) {
            keys.add(new Key(Kind.CHARACTER, c == ' ' ? SPACE : String.valueOf(c)));
        }
        keys.add(new Key(Kind.DELETE, DELETE));
        keys.add(new Key(Kind.ENTER, ENTER));
        for (int i = 0; i < NAMES.length && only == null; i++) {
            if (i != set) {
                keys.add(new Key(Kind.SET, NAMES[i]));
            }
        }
    }

    public void move(int steps) {
        if (!done) {
            index = Math.floorMod(index + (long) steps, keys.size());
        }
    }

    /** The key {@code offset} places after the selected one. */
    public Key at(int offset) {
        return keys.get(Math.floorMod(index + (long) offset, keys.size()));
    }

    public void press() {
        if (done) {
            return;
        }
        Key key = at(0);
        switch (key.kind()) {
            case CHARACTER -> type(key.label().equals(SPACE) ? ' ' : key.label().charAt(0));
            case DELETE -> delete();
            case ENTER -> done = only == null || text.length() == limit;
            case SET -> use(List.of(NAMES).indexOf(key.label()));
        }
    }

    public void type(char c) {
        if (!done && c >= ' ' && c <= '~' && (only == null || only.indexOf(c) >= 0)
                && text.length() < limit) {
            text.append(c);
        }
    }

    public void delete() {
        if (!done && !text.isEmpty()) {
            text.setLength(text.length() - 1);
        }
    }

    public String text() {
        return text.toString();
    }

    /** Enter has been pressed. */
    public boolean done() {
        return done;
    }
}

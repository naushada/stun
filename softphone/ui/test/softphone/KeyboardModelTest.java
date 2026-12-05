package softphone;

import java.util.ArrayList;
import java.util.List;
import java.util.TreeSet;

public final class KeyboardModelTest {
    private static int failures = 0;

    private static void check(boolean ok, String what) {
        if (!ok) {
            System.out.println("FAIL " + what);
            failures++;
        }
    }

    // roll to the key with this label, then press it
    static void choose(KeyboardModel m, String label) {
        for (int i = 0; i < 200 && !m.at(0).label().equals(label); i++) {
            m.move(1);
        }
        check(m.at(0).label().equals(label), "no key " + label);
        m.press();
    }

    private static void codeKeyboard() {
        KeyboardModel c = KeyboardModel.code("abc", 2);
        List<String> labels = new java.util.ArrayList<>();
        for (int i = 0; i < 5; i++) {
            labels.add(c.at(i).label());
        }
        check(labels.equals(List.of("a", "b", "c", KeyboardModel.DELETE, KeyboardModel.ENTER))
                && c.at(5).label().equals("a"), "only the code keys " + labels);
        c.type('z');
        c.type('a');
        c.move(-1);
        c.press();
        check(c.text().equals("a") && !c.done(), "Enter waits for a full code");
        c.type('b');
        c.type('c');
        c.press();
        check(c.text().equals("ab") && c.done(), "then it works");
    }

    public static void main(String[] args) {
        codeKeyboard();
        KeyboardModel m = new KeyboardModel(8);
        check(m.at(0).label().equals("a"), "starts at a: " + m.at(0).label());
        check(m.text().isEmpty() && !m.done(), "empty");

        // the strip goes round, both ways
        m.move(-1);
        check(m.at(0).kind() != KeyboardModel.Kind.CHARACTER, "left of a are the actions");
        m.move(1);
        check(m.at(0).label().equals("a") && m.at(1).label().equals("b"), "back to a");
        m.move(1_000_003);
        m.move(-1_000_003);
        check(m.at(0).label().equals("a"), "big moves");

        choose(m, "h");
        check(m.at(0).label().equals("h"), "stays on the chosen key");
        m.press();
        check(m.text().equals("hh"), "pressed twice: " + m.text());
        choose(m, KeyboardModel.DELETE);
        check(m.text().equals("h"), "delete");
        m.press();
        m.press();
        check(m.text().isEmpty(), "delete when empty does nothing");

        choose(m, "ABC");
        check(m.at(0).label().equals("A"), "upper case, at its start");
        choose(m, "Q");
        choose(m, "123");
        choose(m, "7");
        choose(m, "#+=");
        choose(m, KeyboardModel.SPACE);
        choose(m, "@");
        choose(m, "abc");
        choose(m, "z");
        check(m.text().equals("Q7 @z"), "mixed: [" + m.text() + "]");

        // every printable ASCII character can be typed, once
        var seen = new ArrayList<Character>();
        for (String set : List.of("abc", "ABC", "123", "#+=")) {
            KeyboardModel k = new KeyboardModel(200);
            if (!set.equals("abc")) {
                choose(k, set);
            }
            String first = k.at(0).label();
            do {
                if (k.at(0).kind() == KeyboardModel.Kind.CHARACTER) {
                    String before = k.text();
                    k.press();
                    check(k.text().length() == before.length() + 1, "typed one");
                    seen.add(k.text().charAt(k.text().length() - 1));
                }
                k.move(1);
            } while (!k.at(0).label().equals(first));
        }
        check(seen.size() == 95 && new TreeSet<>(seen).size() == 95
                && new TreeSet<>(seen).first() == ' ' && new TreeSet<>(seen).last() == '~', "all of ASCII " + seen.size());

        // typed directly (a real keyboard), within the limit
        for (char c : "12345é\n\t".toCharArray()) {
            m.type(c);
        }
        check(m.text().equals("Q7 @z123"), "limit and printable only: " + m.text());

        choose(m, KeyboardModel.ENTER);
        check(m.done(), "done");
        m.move(1);
        m.press();
        m.type('x');
        m.delete();
        check(m.text().equals("Q7 @z123"), "nothing changes after Enter");

        // the countdown: expires once, unless the user touches something
        Countdown c = new Countdown(3);
        check(c.running() && c.left() == 3, "starts");
        check(!c.tick() && !c.tick() && c.left() == 1, "counting");
        check(c.tick(), "expires");
        check(!c.running() && !c.tick(), "only once");
        c = new Countdown(15);
        c.tick();
        c.stop();
        check(!c.running(), "stopped");
        for (int i = 0; i < 100; i++) {
            check(!c.tick(), "never expires after input");
        }
        check(!new Countdown(0).running(), "none wanted");

        if (failures > 0) System.exit(1);
        System.out.println("KeyboardModel: all tests passed");
    }
}

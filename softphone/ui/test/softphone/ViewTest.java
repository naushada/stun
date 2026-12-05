package softphone;

import javafx.application.Platform;
import javafx.scene.Scene;
import javafx.scene.image.PixelReader;
import javafx.scene.image.WritableImage;
import javafx.scene.input.KeyCode;
import javafx.scene.input.KeyEvent;
import javafx.scene.input.MouseButton;
import javafx.scene.input.MouseEvent;
import javafx.scene.input.ScrollEvent;
import javafx.stage.Stage;

import javax.imageio.ImageIO;
import java.awt.image.BufferedImage;
import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/** Drives the real view on a virtual display. SHOTS=<dir> saves screenshots. */
public final class ViewTest {
    private static int failures = 0;

    private static void check(boolean ok, String what) {
        if (!ok) {
            System.out.println("FAIL " + what);
            failures++;
        }
    }

    private static Event event(Event.Type type) {
        return new Event(type, 0, "");
    }

    private static long now = 0;  // the views' clock, in nanoseconds

    private static void later(double seconds) {
        now += (long) (seconds * 1e9);
    }

    private static void send(SoftphoneView v, javafx.event.EventType<KeyEvent> type, KeyCode code) {
        v.wheel.fireEvent(new KeyEvent(type, "", "", code, false, false, false, false));
    }

    // a key pressed and let go, well after the one before
    private static void key(SoftphoneView v, KeyCode code) {
        later(2);
        send(v, KeyEvent.KEY_PRESSED, code);
        send(v, KeyEvent.KEY_RELEASED, code);
    }

    // one detent of a thumb wheel; positive is away from the user (up the list)
    private static void roll(SoftphoneView v, double delta) {
        roll(v.wheel, delta);
    }

    private static void roll(javafx.scene.Node node, double delta) {
        node.fireEvent(new ScrollEvent(ScrollEvent.SCROLL, 0, 0, 0, 0, false, false, false, false,
                false, false, 0, delta, 0, delta, ScrollEvent.HorizontalTextScrollUnits.NONE, 0,
                ScrollEvent.VerticalTextScrollUnits.NONE, 0, 0, null));
    }

    private static void press(SoftphoneView v, MouseButton button) {
        later(2);
        click(v, button);
    }

    private static void press(javafx.scene.Node node, MouseButton button) {
        click(node, button);
    }

    private static void click(SoftphoneView v, MouseButton button) {
        click(v.wheel, button);
    }

    private static void click(javafx.scene.Node node, MouseButton button) {
        node.fireEvent(new MouseEvent(MouseEvent.MOUSE_CLICKED, 0, 0, 0, 0, button, 1, false,
                false, false, false, false, button == MouseButton.MIDDLE, false, false, false, true, null));
    }

    // Rolling and pressing, as on a BlackBerry thumb wheel.
    private static void thumbWheel() {
        List<String> sent = new ArrayList<>();
        SoftphoneView v = new SoftphoneView(sent::add);
        v.clock = () -> now;
        List<Peer> peers = new ArrayList<>();
        for (int i = 0; i < 40; i++) {
            peers.add(new Peer("sip:u" + i + "@h", "U" + i));
        }
        v.setPeers(peers);

        key(v, KeyCode.ENTER);
        check(sent.isEmpty(), "no call before registration");
        v.apply(event(Event.Type.REGISTERED));

        for (int i = 0; i < 30; i++) {
            roll(v, -40);  // the usual size of a notch
        }
        check(chosen(v).equals("U30"), "one notch, one name: " + chosen(v));
        roll(v, 40);
        check(chosen(v).equals("U29"), "roll back: " + chosen(v));
        for (int i = 0; i < 4; i++) {
            roll(v, -10);  // a smooth device: one name per row height
        }
        check(chosen(v).equals("U30"), "small steps add up: " + chosen(v));

        press(v, MouseButton.PRIMARY);  // clicking the background is not a call
        check(sent.isEmpty(), "left click does not call");
        press(v, MouseButton.MIDDLE);
        check(sent.equals(List.of("CALL sip:u30@h")), "wheel press calls " + sent);
        check(v.hint.getText().equals("Press the wheel to hang up"), "hint " + v.hint.getText());
        roll(v, -40);
        check(chosen(v).equals("U30"), "rolling does nothing during a call");
        later(0.4);
        click(v, MouseButton.MIDDLE);  // a double press or switch bounce
        check(sent.size() == 1, "second press too soon is ignored");
        press(v, MouseButton.MIDDLE);
        check(sent.equals(List.of("CALL sip:u30@h", "HANGUP")), "press hangs up " + sent);
        press(v, MouseButton.MIDDLE);
        check(sent.size() == 2, "nothing to do while ending");
        v.apply(new Event(Event.Type.ENDED, 0, "hung up"));
        later(0.4);
        click(v, MouseButton.MIDDLE);
        check(sent.size() == 2, "a press just as the call ends does not redial");
        key(v, KeyCode.ENTER);
        check(sent.size() == 3, "enter calls");

        // held down, a key repeats: that must not hang up
        later(2);
        send(v, KeyEvent.KEY_PRESSED, KeyCode.ENTER);
        check(sent.get(sent.size() - 1).equals("HANGUP"), "enter hangs up " + sent);
        v.apply(new Event(Event.Type.ENDED, 0, "hung up"));
        later(2);
        send(v, KeyEvent.KEY_PRESSED, KeyCode.ENTER);  // still held: a repeat
        check(sent.size() == 4, "a held key does not call again " + sent);
        send(v, KeyEvent.KEY_RELEASED, KeyCode.ENTER);
        check(v.hint.getText().equals("Press the wheel to call"), "hint " + v.hint.getText());
    }

    // The list is refreshed while the softphone is in use.
    private static void refreshing() {
        List<String> sent = new ArrayList<>();
        SoftphoneView v = new SoftphoneView(sent::add);
        v.clock = () -> now;
        v.apply(event(Event.Type.REGISTERED));
        Peer a = new Peer("sip:a@h", "A"), b = new Peer("sip:b@h", "B"), c = new Peer("sip:c@h", "C");
        v.setPeers(List.of(a, b, c));
        key(v, KeyCode.DOWN);

        v.call.fire();  // calling B
        v.setPeers(List.of(a, c));  // B drops off the list during the call
        check(chosen(v).equals("B"), "the one being called stays shown: " + chosen(v));
        v.apply(new Event(Event.Type.ENDED, 0, "hung up"));
        check(chosen(v).equals("C"), "then the new list, at the same place: " + chosen(v));

        // gone while choosing: do not let a press call whoever slid into place at once
        v.setPeers(List.of(a, b, c));
        check(chosen(v).equals("C"), "kept: " + chosen(v));
        v.setPeers(List.of(a, b));
        check(chosen(v).equals("B"), "nearest place: " + chosen(v));
        int before = sent.size();
        press(v, MouseButton.MIDDLE);
        check(sent.size() == before, "a press right after the choice changed does not call");
        press(v, MouseButton.MIDDLE);
        check(sent.size() == before + 1, "the next press does");
        v.apply(new Event(Event.Type.ENDED, 0, "hung up"));

        v.setPeers(List.of(a));
        key(v, KeyCode.UP);  // moving the wheel also counts as having seen it
        key(v, KeyCode.ENTER);
        check(sent.size() == before + 2, "call after moving");
    }

    private static void on(javafx.scene.Node node, javafx.scene.input.KeyCode code, String typed) {
        node.fireEvent(new KeyEvent(KeyEvent.KEY_PRESSED, "", "", code, false, false, false, false));
        if (!typed.isEmpty()) {
            node.fireEvent(new KeyEvent(KeyEvent.KEY_TYPED, typed, "", KeyCode.UNDEFINED, false, false, false, false));
        }
        node.fireEvent(new KeyEvent(KeyEvent.KEY_RELEASED, "", "", code, false, false, false, false));
    }

    private static void keyboard() {
        List<String> done = new ArrayList<>();
        java.util.function.Consumer<java.util.Optional<String>> result = r -> done.add(r.orElse("(keep)"));

        // nobody there: the earlier value is used
        KeyboardView k = new KeyboardView("Password", true, 3, result);
        check(k.countdown.getText().contains("3"), "countdown shown " + k.countdown.getText());
        k.tick();
        k.tick();
        check(done.isEmpty(), "not yet");
        k.tick();
        k.tick();
        check(done.equals(List.of("(keep)")), "expired once " + done);

        // any input stops the countdown for good: a roll, a press or a key
        for (int way = 0; way < 3; way++) {
            done.clear();
            k = new KeyboardView("Password", true, 3, result);
            if (way == 0) on(k, KeyCode.DOWN, "");
            if (way == 1) on(k, KeyCode.ENTER, "");
            if (way == 2) on(k, KeyCode.X, "x");
            for (int i = 0; i < 10; i++) {
                k.tick();
            }
            check(done.isEmpty() && !k.countdown.isVisible(), "input " + way + " stops the countdown " + done);
        }

        // typing with the wheel; the password is masked except the last character
        done.clear();
        k = new KeyboardView("Password", true, 15, result);
        on(k, KeyCode.ENTER, "");  // a
        on(k, KeyCode.DOWN, "");
        on(k, KeyCode.ENTER, "");  // b
        check(k.entry.getText().equals("\u2022b_"), "masked [" + k.entry.getText() + "]");
        for (int i = 0; i < 100 && !k.selectedLabel().equals(KeyboardModel.ENTER); i++) {
            on(k, KeyCode.DOWN, "");
        }
        Scene scene = new Scene(k, 480, 360);
        scene.getStylesheets().add(SoftphoneApp.class.getResource("softphone.css").toExternalForm());
        k.applyCss();
        k.layout();
        shot(scene, "keyboard");
        on(k, KeyCode.ENTER, "");
        on(k, KeyCode.ENTER, "");
        check(done.equals(List.of("ab")), "saved once " + done);

        // Enter with nothing typed keeps the earlier value; a name is not masked
        done.clear();
        k = new KeyboardView("Username", false, 0, result);
        check(!k.countdown.isVisible(), "nothing saved: no countdown");
        on(k, KeyCode.A, "n");
        on(k, KeyCode.B, "o");
        check(k.entry.getText().equals("no_"), "shown [" + k.entry.getText() + "]");
        on(k, KeyCode.BACK_SPACE, "\b");
        on(k, KeyCode.BACK_SPACE, "\b");
        for (int i = 0; i < 100 && !k.selectedLabel().equals(KeyboardModel.ENTER); i++) {
            roll(k, -40);
        }
        press(k, MouseButton.MIDDLE);
        check(done.equals(List.of("(keep)")), "empty entry " + done);
    }

    private static void type(javafx.scene.Parent screen, String text) {
        for (char c : text.toCharArray()) {
            on(screen, KeyCode.A, String.valueOf(c));
        }
        KeyboardView keyboard = (KeyboardView) screen;
        for (int i = 0; i < 100 && !keyboard.selectedLabel().equals(KeyboardModel.ENTER); i++) {
            on(screen, KeyCode.DOWN, "");
        }
        on(screen, KeyCode.ENTER, "");  // the press that saves
    }

    // The setup screens take over the window and give it back.
    private static void setupScreens() {
        List<String> sent = new ArrayList<>();
        SoftphoneView main = new SoftphoneView(sent::add);
        Scene scene = new Scene(main, 480, 360);
        Stage stage = new Stage();
        stage.setScene(scene);
        stage.show();
        SetupScreens setup = new SetupScreens(scene, main, main.wheel, sent::add);
        check(scene.getRoot() == main, "nothing before start");
        setup.start();
        check(scene.getRoot() instanceof KeyboardView, "starts with setup");
        setup.event(event(Event.Type.NEED_ACCOUNT));
        check(!((KeyboardView) scene.getRoot()).countdown.isVisible(), "no countdown with nothing saved");
        type(scene.getRoot(), "alice");
        type(scene.getRoot(), "secret");
        check(sent.equals(List.of("ACCOUNT alice secret")), "sent " + sent.size());
        check(scene.getRoot() == main, "back to the main screen");
        setup.event(new Event(Event.Type.REGISTER_FAILED, 401, ""));
        check(scene.getRoot() instanceof KeyboardView, "asks again when refused");
        type(scene.getRoot(), "alice");
        type(scene.getRoot(), "better");
        setup.event(event(Event.Type.REGISTERED));
        check(scene.getRoot() == main && sent.size() == 2, "accepted");
        stage.close();
    }

    // The Wi-Fi screen with a stand-in helper process. Runs on the test's thread.
    private static void wifiScreens() throws Exception {
        java.nio.file.Path log = java.nio.file.Files.createTempFile("wifi", ".log");
        java.nio.file.Path script = java.nio.file.Files.createTempFile("wifi", ".sh");
        java.nio.file.Files.writeString(script, """
                while read line; do
                  echo "$line" >> "$1"
                  case "$line" in
                    SCAN) echo NEED_NETWORK; echo "NETWORK 686f6d65 -40 secured"; echo SCAN_END ;;
                    CONNECT*) echo CONNECTED ;;
                    USE_SAVED) sleep 1; echo CONNECTED ;;
                    QUIT) exit 0 ;;
                  esac
                done
                """);
        Scene[] scene = new Scene[1];
        var done = new java.util.concurrent.CountDownLatch(1);
        onFx(() -> {
            scene[0] = new Scene(new javafx.scene.layout.VBox(), 480, 360);
            scene[0].getStylesheets().add(SoftphoneApp.class.getResource("softphone.css").toExternalForm());
            new WifiScreens(scene[0], false, done::countDown)
                    .start(List.of("sh", script.toString(), log.toString()));
        });
        PeerWheel wheel = waitFor(scene, PeerWheel.class);
        onFx(() -> {
            check(wheel.selected().map(Peer::name).equals(java.util.Optional.of("home")), "network listed");
            on(wheel, KeyCode.ENTER, "");
        });
        KeyboardView keyboard = waitFor(scene, KeyboardView.class);
        onFx(() -> type(keyboard, "password1"));
        check(done.await(10, java.util.concurrent.TimeUnit.SECONDS), "finished");
        for (int i = 0; i < 100 && !java.nio.file.Files.readString(log).contains("QUIT"); i++) {
            Thread.sleep(50);
        }
        String sent = java.nio.file.Files.readString(log);
        check(sent.equals("SCAN\nCONNECT 686f6d65 password1\nQUIT\n"), "helper got " + sent);
        // the saved network first: no list, unless the wheel is pressed
        for (boolean press : new boolean[] {false, true}) {
            java.nio.file.Files.writeString(log, "");
            var over = new java.util.concurrent.CountDownLatch(1);
            onFx(() -> new WifiScreens(scene[0], true, over::countDown)
                    .start(List.of("sh", script.toString(), log.toString())));
            if (press) {
                onFx(() -> scene[0].getRoot().fireEvent(new KeyEvent(KeyEvent.KEY_PRESSED, "", "",
                        KeyCode.ENTER, false, false, false, false)));
                waitFor(scene, PeerWheel.class);
                check(over.getCount() == 1, "stays for a choice");
            } else {
                check(over.await(10, java.util.concurrent.TimeUnit.SECONDS), "straight on");
            }
            for (int i = 0; i < 100 && java.nio.file.Files.readString(log).lines().count() < 2; i++) {
                Thread.sleep(50);
            }
            String got = java.nio.file.Files.readString(log);
            check(got.equals(press ? "USE_SAVED\nSCAN\n" : "USE_SAVED\nQUIT\n"), "helper got " + got);
        }
        java.nio.file.Files.delete(log);
        java.nio.file.Files.delete(script);
    }

    private static void onFx(Runnable action) throws Exception {
        var ran = new java.util.concurrent.FutureTask<Void>(action, null);
        javafx.application.Platform.runLater(ran);
        ran.get(10, java.util.concurrent.TimeUnit.SECONDS);
    }

    // The first node of this type to appear on the screen.
    private static <T> T waitFor(Scene[] scene, Class<T> type) throws Exception {
        List<T> found = new ArrayList<>();
        for (int i = 0; i < 100 && found.isEmpty(); i++) {
            onFx(() -> {
                var root = scene[0].getRoot();
                if (type.isInstance(root)) {
                    found.add(type.cast(root));
                }
                root.getChildrenUnmodifiable().stream().filter(type::isInstance)
                        .forEach(n -> found.add(type.cast(n)));
            });
            Thread.sleep(50);
        }
        return found.get(0);
    }

    private static String chosen(SoftphoneView v) {
        return v.wheel.selected().map(Peer::name).orElse("-");
    }

    private static void shot(Scene scene, String name) {
        String dir = System.getenv("SHOTS");
        if (dir == null) {
            return;
        }
        WritableImage image = scene.snapshot(null);
        PixelReader pixels = image.getPixelReader();
        BufferedImage out = new BufferedImage((int) image.getWidth(), (int) image.getHeight(),
                BufferedImage.TYPE_INT_ARGB);
        for (int y = 0; y < out.getHeight(); y++) {
            for (int x = 0; x < out.getWidth(); x++) {
                out.setRGB(x, y, pixels.getArgb(x, y));
            }
        }
        try {
            ImageIO.write(out, "png", new File(dir, name + ".png"));
        } catch (java.io.IOException e) {
            check(false, "screenshot " + e);
        }
    }

    private static void run() {
        List<String> sent = new ArrayList<>();
        boolean[] alive = {true};
        SoftphoneView v = new SoftphoneView(line -> alive[0] && sent.add(line));
        Scene scene = new Scene(v, 480, 360);
        scene.getStylesheets().add(SoftphoneApp.class.getResource("softphone.css").toExternalForm());
        Stage stage = new Stage();
        stage.setScene(scene);
        stage.show();

        check(v.call.isDisable() && v.disconnect.isDisable(), "both off at start");
        v.apply(event(Event.Type.REGISTERED));
        check(v.call.isDisable(), "no call without peers");
        v.setPeers(List.of(new Peer("sip:alice@h", "Alice"), new Peer("sip:bob@h", "Bob"),
                new Peer("sip:c@h", "Carol_x"), new Peer("sip:d@h", "Dave")));
        check(!v.call.isDisable() && v.disconnect.isDisable(), "ready");
        check(!v.notice.isVisible(), "notice hidden");

        check(chosen(v).equals("Alice"), "first chosen");
        key(v, KeyCode.UP);
        check(chosen(v).equals("Alice"), "stops at the top");
        key(v, KeyCode.DOWN);
        check(chosen(v).equals("Bob"), "down");
        for (int i = 0; i < 9; i++) {
            key(v, KeyCode.DOWN);
        }
        check(chosen(v).equals("Dave"), "stops at the bottom");
        key(v, KeyCode.UP);
        v.setPeers(List.of(new Peer("sip:new@h", "New"), new Peer("sip:c@h", "Carol_x")));
        check(chosen(v).equals("Carol_x"), "choice kept over a reload");
        v.applyCss();
        v.layout();
        shot(scene, "ready");

        v.call.fire();
        check(sent.equals(List.of("CALL sip:c@h")), "call sent " + sent);
        check(v.call.isDisable() && !v.disconnect.isDisable(), "calling");
        key(v, KeyCode.UP);
        check(chosen(v).equals("Carol_x"), "wheel fixed during a call");
        v.apply(event(Event.Type.CONNECTED));
        check(v.status.getText().equals("Connected"), "status " + v.status.getText());
        v.applyCss();
        v.layout();
        shot(scene, "connected");

        v.disconnect.fire();
        check(sent.equals(List.of("CALL sip:c@h", "HANGUP")), "hangup sent " + sent);
        check(v.call.isDisable() && v.disconnect.isDisable(), "ending");
        v.apply(new Event(Event.Type.ENDED, 0, "hung up"));
        check(!v.call.isDisable(), "ready again");

        alive[0] = false;  // the command cannot be sent
        v.call.fire();
        check(v.status.getText().equals("SIP client stopped") && v.call.isDisable(), "send failed");
        v.notice("Cannot load the peer list, retrying");
        v.setPrefSize(320, 360);
        stage.setWidth(320);
        v.applyCss();
        v.layout();
        shot(scene, "stopped");
        stage.close();
    }

    public static void main(String[] args) throws Exception {
        CountDownLatch done = new CountDownLatch(1);
        Platform.setImplicitExit(false);  // tests close windows and go on
        Platform.startup(() -> {
            try {
                run();
                thumbWheel();
                refreshing();
                keyboard();
                setupScreens();
            } catch (Throwable t) {
                t.printStackTrace();
                failures++;
            } finally {
                done.countDown();
            }
        });
        check(done.await(60, TimeUnit.SECONDS), "finished");
        wifiScreens();  // needs the JavaFX thread free between steps
        Platform.exit();
        if (failures > 0) System.exit(1);
        System.out.println("View: all tests passed");
        System.exit(0);
    }
}

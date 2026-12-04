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

    private static void key(SoftphoneView v, KeyCode code) {
        v.wheel.fireEvent(new KeyEvent(KeyEvent.KEY_PRESSED, "", "", code, false, false, false, false));
    }

    // one detent of a thumb wheel; positive is away from the user (up the list)
    private static void roll(SoftphoneView v, double delta) {
        v.wheel.fireEvent(new ScrollEvent(ScrollEvent.SCROLL, 0, 0, 0, 0, false, false, false, false,
                false, false, 0, delta, 0, delta, ScrollEvent.HorizontalTextScrollUnits.NONE, 0,
                ScrollEvent.VerticalTextScrollUnits.NONE, 0, 0, null));
    }

    private static void press(SoftphoneView v, MouseButton button) {
        v.wheel.fireEvent(new MouseEvent(MouseEvent.MOUSE_CLICKED, 0, 0, 0, 0, button, 1, false,
                false, false, false, false, button == MouseButton.MIDDLE, false, false, false, true, null));
    }

    // Rolling and pressing, as on a BlackBerry thumb wheel.
    private static void thumbWheel() {
        List<String> sent = new ArrayList<>();
        SoftphoneView v = new SoftphoneView(sent::add);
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
        press(v, MouseButton.MIDDLE);
        key(v, KeyCode.ENTER);
        roll(v, -40);
        check(sent.size() == 1 && chosen(v).equals("U30"), "pressing again does nothing, never hangs up");
        v.apply(new Event(Event.Type.ENDED, 0, "hung up"));
        key(v, KeyCode.ENTER);
        check(sent.size() == 2, "enter calls");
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
        Platform.startup(() -> {
            try {
                run();
                thumbWheel();
            } catch (Throwable t) {
                t.printStackTrace();
                failures++;
            } finally {
                done.countDown();
            }
        });
        check(done.await(60, TimeUnit.SECONDS), "finished");
        Platform.exit();
        if (failures > 0) System.exit(1);
        System.out.println("View: all tests passed");
        System.exit(0);
    }
}

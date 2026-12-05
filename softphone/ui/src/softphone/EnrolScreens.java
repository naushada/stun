package softphone;

import javafx.geometry.Insets;
import javafx.geometry.Pos;
import javafx.scene.Node;
import javafx.scene.Parent;
import javafx.scene.Scene;
import javafx.scene.control.Label;
import javafx.scene.layout.VBox;

import java.util.function.BooleanSupplier;
import java.util.function.Consumer;

/**
 * Shows the activation code screen, or a waiting message, in place of the main
 * screen while the device is not enrolled. JavaFX thread only.
 */
final class EnrolScreens {
    private static final String CODE_KEYS = "abcdefghjkmnpqrstuvwxyz";  // no i, l, o

    private final Scene scene;
    private final Parent main;
    private final Node mainFocus;
    private final BooleanSupplier callActive;
    private final Consumer<String> code;
    private final Label waiting = new Label();
    private final VBox waitingPage = new VBox(waiting);
    private KeyboardView keyboard;
    private EnrolFlow.Status status = EnrolFlow.Status.CHECKING;
    private boolean usable = false;  // logins are saved: calls work
    private String message = "";
    private boolean started = false;
    private boolean clientAlive = true;

    EnrolScreens(Scene scene, Parent main, Node mainFocus, BooleanSupplier callActive,
            Consumer<String> code) {
        this.scene = scene;
        this.main = main;
        this.mainFocus = mainFocus;
        this.callActive = callActive;
        this.code = code;
        waiting.getStyleClass().add("status");
        waiting.setWrapText(true);
        waitingPage.getStyleClass().add("softphone");
        waitingPage.setAlignment(Pos.CENTER);
        waitingPage.setPadding(new Insets(12));
    }

    /** Begin showing screens. States given before this are remembered. */
    void start() {
        started = true;
        update();
    }

    void state(EnrolFlow.Status status, boolean usable, String message) {
        this.status = status;
        this.usable = usable;
        this.message = message;
        update();
    }

    void clientGone() {
        clientAlive = false;
        update();
    }

    /** Call again when a call has ended: a screen may have been held back. */
    void update() {
        if (!started) {
            return;
        }
        if (usable || !clientAlive) {
            discard();
            show(main, mainFocus);
        } else if (callActive.getAsBoolean()) {
            return;  // never take the hang-up button away
        } else if (status == EnrolFlow.Status.NEED_CODE) {
            if (keyboard == null) {
                keyboard = new KeyboardView("", false, 0, KeyboardModel.code(CODE_KEYS, 10),
                        "Roll to a letter, press to choose. Enter works after 10 letters.",
                        entered -> {
                            keyboard = null;
                            entered.ifPresent(code);
                        });
            }
            keyboard.title.setText(message.isEmpty() ? "Enter activation code"
                    : message + ". Enter activation code");
            show(keyboard, keyboard);
        } else {
            discard();
            String doing = status == EnrolFlow.Status.CHECKING ? "Starting" : "Activating";
            waiting.setText(message.isEmpty() ? doing : doing + "\n" + message);
            show(waitingPage, waitingPage);
        }
    }

    private void show(Parent page, Node focus) {
        if (scene.getRoot() != page) {
            scene.setRoot(page);
            focus.requestFocus();
        }
    }

    private void discard() {
        if (keyboard != null) {
            keyboard.close();
            keyboard = null;
        }
    }
}

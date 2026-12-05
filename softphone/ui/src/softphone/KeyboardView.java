package softphone;

import javafx.animation.Animation;
import javafx.animation.KeyFrame;
import javafx.animation.Timeline;
import javafx.geometry.Insets;
import javafx.geometry.Pos;
import javafx.scene.control.Label;
import javafx.scene.input.KeyCode;
import javafx.scene.input.KeyEvent;
import javafx.scene.input.MouseButton;
import javafx.scene.input.MouseEvent;
import javafx.scene.input.ScrollEvent;
import javafx.scene.layout.HBox;
import javafx.scene.layout.VBox;
import javafx.util.Duration;

import java.util.Optional;
import java.util.function.Consumer;

/**
 * One setup question, answered with the wheel: roll along the strip, press to
 * choose. A real keyboard works too. Give it the focus; use on the JavaFX thread.
 */
public final class KeyboardView extends VBox {
    private static final int SIDE = 3;  // keys shown on each side of the selection
    private static final double NOTCH = 36;
    private static final int LIMIT = 64;  // a Wi-Fi password is at most this long

    final Label entry = new Label();
    final Label countdown = new Label();
    final Label title = new Label();

    private final KeyboardModel model;
    private final Label[] strip = new Label[2 * SIDE + 1];
    private final Countdown timer;
    private final boolean secret;
    private final Consumer<Optional<String>> onDone;
    private final Timeline seconds = new Timeline(new KeyFrame(Duration.seconds(1), e -> tick()));
    private double scrolled = 0;
    private boolean enterHeld = false;
    private boolean finished = false;

    /**
     * @param wait seconds before the earlier value is used; 0 = no countdown
     *             (nothing saved yet)
     * @param onDone called once: the new text, or empty to keep the earlier value
     */
    public KeyboardView(String question, boolean secret, int wait, Consumer<Optional<String>> onDone) {
        this(question, secret, wait, new KeyboardModel(LIMIT),
                "Roll to a key, press to choose. Enter saves; empty keeps the earlier value.", onDone);
    }

    KeyboardView(String question, boolean secret, int wait, KeyboardModel model, String help,
            Consumer<Optional<String>> onDone) {
        this.model = model;
        this.secret = secret;
        this.onDone = onDone;
        this.timer = new Countdown(wait);
        getStyleClass().add("softphone");
        setSpacing(18);
        setPadding(new Insets(12));
        setAlignment(Pos.CENTER);
        setFocusTraversable(true);

        title.setText(question);
        title.setMnemonicParsing(false);
        title.setWrapText(true);
        title.getStyleClass().add("status");
        entry.getStyleClass().add("entry");
        entry.setMnemonicParsing(false);
        countdown.getStyleClass().add("notice");
        HBox keys = new HBox(4);
        keys.setAlignment(Pos.CENTER);
        for (int i = 0; i < strip.length; i++) {
            Label key = new Label();
            key.setMnemonicParsing(false);  // "_" is a key too
            key.setAlignment(Pos.CENTER);
            key.setMinSize(i == SIDE ? 64 : 40, 48);
            key.getStyleClass().addAll("key", i == SIDE ? "key-chosen" : "key-near");
            strip[i] = key;
            keys.getChildren().add(key);
        }
        Label hint = new Label(help);
        hint.getStyleClass().add("hint");
        hint.setWrapText(true);
        getChildren().addAll(title, entry, keys, countdown, hint);

        addEventHandler(KeyEvent.KEY_PRESSED, this::keyPressed);
        addEventHandler(KeyEvent.KEY_RELEASED, e -> {
            if (e.getCode() == KeyCode.ENTER) {
                enterHeld = false;
            }
        });
        addEventHandler(KeyEvent.KEY_TYPED, e -> {
            String c = e.getCharacter();
            if (c.length() == 1 && c.charAt(0) >= ' ' && c.charAt(0) <= '~') {
                touched();
                model.type(c.charAt(0));
                show();
            }
        });
        setOnScroll(e -> {
            scroll(e);
            e.consume();
        });
        addEventHandler(MouseEvent.MOUSE_CLICKED, e -> {
            if (e.getButton() == MouseButton.MIDDLE) {
                press();
            }
        });

        seconds.setCycleCount(Animation.INDEFINITE);
        if (timer.running()) {
            seconds.play();
        }
        show();
    }

    /** The screen is being taken away: it will not call back any more. */
    void close() {
        finished = true;
        seconds.stop();
    }

    String selectedLabel() {
        return model.at(0).label();
    }

    /** One second of the countdown. */
    void tick() {
        if (timer.tick()) {
            finish(Optional.empty());
        }
        show();
    }

    private void keyPressed(KeyEvent e) {
        switch (e.getCode()) {
            case UP, LEFT -> roll(-1);
            case DOWN, RIGHT -> roll(1);
            case BACK_SPACE -> {
                touched();
                model.delete();
                show();
            }
            case ENTER -> {
                if (!enterHeld) {  // a held key repeats
                    enterHeld = true;
                    press();
                }
            }
            default -> {
                return;
            }
        }
        e.consume();
    }

    private void scroll(ScrollEvent e) {
        // a wheel notch moves one key; smooth devices one per notch's distance
        double delta = e.isInertia() ? 0 : e.getDeltaY();
        int steps;
        if (Math.abs(delta) >= NOTCH) {
            steps = (int) Math.signum(delta);
            scrolled = 0;
        } else {
            scrolled += delta;
            steps = (int) (scrolled / NOTCH);
            scrolled -= steps * NOTCH;
        }
        if (steps != 0) {
            roll(-steps);
        }
    }

    private void roll(int steps) {
        touched();
        model.move(steps);
        show();
    }

    private void press() {
        touched();
        model.press();
        if (model.done()) {
            finish(Optional.of(model.text()).filter(t -> !t.isEmpty()));
        }
        show();
    }

    private void touched() {
        timer.stop();
        seconds.stop();
    }

    private void finish(Optional<String> result) {
        if (!finished) {
            finished = true;
            seconds.stop();
            onDone.accept(result);
        }
    }

    private void show() {
        String text = model.text();
        if (secret && !text.isEmpty()) {  // the last character stays visible
            text = "•".repeat(text.length() - 1) + text.charAt(text.length() - 1);
        }
        entry.setText(text + "_");
        for (int i = 0; i < strip.length; i++) {
            strip[i].setText(model.at(i - SIDE).label());
        }
        countdown.setVisible(timer.running());
        countdown.setText("Using the earlier value in " + timer.left() + " s");
    }
}

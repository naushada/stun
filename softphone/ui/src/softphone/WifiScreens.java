package softphone;

import javafx.animation.Animation;
import javafx.animation.KeyFrame;
import javafx.animation.Timeline;
import javafx.application.Platform;
import javafx.geometry.Insets;
import javafx.geometry.Pos;
import javafx.scene.Scene;
import javafx.scene.control.Label;
import javafx.scene.input.KeyCode;
import javafx.scene.input.KeyEvent;
import javafx.scene.input.MouseButton;
import javafx.scene.input.MouseEvent;
import javafx.scene.input.ScrollEvent;
import javafx.scene.layout.VBox;
import javafx.util.Duration;

import java.io.IOException;
import java.util.List;
import java.util.Optional;
import java.util.function.Predicate;

/** Shows WifiFlow's steps in the window, then calls onDone once. JavaFX thread only. */
final class WifiScreens {
    private final WifiFlow flow;
    private final Scene scene;
    private final Runnable onDone;
    private Predicate<String> send = line -> false;
    private WifiFlow.View shown;
    private KeyboardView keyboard;
    private final Timeline seconds = new Timeline(new KeyFrame(Duration.seconds(1), e -> tick()));
    private Countdown timer = new Countdown(0);
    private Label countdown = new Label();
    private boolean finished = false;

    /** @param savedFirst connect to the saved network without asking */
    WifiScreens(Scene scene, boolean savedFirst, Runnable onDone) {
        this.flow = savedFirst ? WifiFlow.savedFirst() : new WifiFlow();
        this.scene = scene;
        this.onDone = onDone;
        seconds.setCycleCount(Animation.INDEFINITE);
    }

    /** Run wifi-helper and talk to it over its pipes. */
    void start(List<String> command) {
        try {
            Process helper = new ProcessBuilder(command)
                    .redirectError(ProcessBuilder.Redirect.INHERIT).start();
            ClientLink link = new ClientLink(helper.getInputStream(), helper.getOutputStream(),
                    line -> Platform.runLater(() -> event(line)),
                    () -> Platform.runLater(this::closed));
            send = link::send;
            link.start();
            send.test(flow.start());
            update();
        } catch (IOException e) {
            System.err.println("softphone: cannot start the Wi-Fi helper: " + e.getMessage());
            closed();
        }
    }

    private void event(String line) {
        flow.event(line).ifPresent(send::test);
        update();
    }

    private void closed() {
        flow.closed();
        update();
    }

    private void act(Optional<String> command) {
        command.ifPresent(send::test);
        shown = null;
        update();
    }

    private void tick() {
        if (timer.tick()) {
            seconds.stop();
            act(flow.expired());
        } else {
            showCountdown();
        }
    }

    private void touched() {
        timer.stop();
        seconds.stop();
        showCountdown();
    }

    private void showCountdown() {
        countdown.setVisible(timer.running());
        countdown.setText("Using the saved network in " + timer.left() + " s");
    }

    private void update() {
        WifiFlow.View view = flow.view();
        if (finished || view.equals(shown)) {
            return;
        }
        shown = view;
        seconds.stop();
        if (keyboard != null) {
            keyboard.close();
            keyboard = null;
        }
        switch (view.kind()) {
            case AUTO -> showAuto(view.title());
            case WAITING -> scene.setRoot(page(view.title()));
            case LIST -> showList(view);
            case PASSWORD -> {
                keyboard = new KeyboardView(view.title(), true, 0, entered -> act(flow.password(entered)));
                scene.setRoot(keyboard);
                keyboard.requestFocus();
            }
            case DONE -> {
                finished = true;
                send.test("QUIT");
                onDone.run();
            }
        }
    }

    private VBox page(String title) {
        Label heading = new Label(title);
        heading.getStyleClass().add("status");
        heading.setMnemonicParsing(false);
        heading.setWrapText(true);
        VBox page = new VBox(12, heading);
        page.getStyleClass().add("softphone");
        page.setPadding(new Insets(12));
        page.setAlignment(Pos.CENTER);
        return page;
    }

    private void showAuto(String title) {
        VBox page = page(title);
        Label hint = new Label("Press the wheel to choose another network");
        hint.getStyleClass().add("hint");
        page.getChildren().add(hint);
        Runnable press = () -> {
            flow.interrupt();
            update();
        };
        page.addEventHandler(MouseEvent.MOUSE_CLICKED, e -> {
            if (e.getButton() == MouseButton.MIDDLE) {
                press.run();
            }
        });
        page.addEventHandler(KeyEvent.KEY_PRESSED, e -> {
            if (e.getCode() == KeyCode.ENTER) {
                press.run();
            }
        });
        page.setFocusTraversable(true);
        scene.setRoot(page);
        page.requestFocus();
    }

    private void showList(WifiFlow.View view) {
        VBox page = page(view.title());
        PeerWheel wheel = new PeerWheel();
        wheel.setPeers(view.items());
        wheel.setOnPress(() -> wheel.selected().ifPresent(item -> act(flow.choose(item.uri()))));
        countdown = new Label();
        countdown.getStyleClass().add("notice");
        page.getChildren().addAll(wheel, countdown);
        // any roll, press or key means someone is there
        page.addEventFilter(ScrollEvent.SCROLL, e -> touched());
        page.addEventFilter(MouseEvent.MOUSE_PRESSED, e -> touched());
        page.addEventFilter(KeyEvent.KEY_PRESSED, e -> touched());
        timer = new Countdown(view.seconds());
        showCountdown();
        if (timer.running()) {
            seconds.playFromStart();
        }
        scene.setRoot(page);
        wheel.requestFocus();
    }
}

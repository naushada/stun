package softphone;

import javafx.scene.Node;
import javafx.scene.Parent;
import javafx.scene.Scene;

import java.util.Optional;
import java.util.function.Predicate;

/** Shows SetupFlow's questions in place of the main screen. JavaFX thread only. */
final class SetupScreens {
    private final SetupFlow flow = new SetupFlow();
    private final Scene scene;
    private final Parent main;
    private final Node mainFocus;
    private final Predicate<String> send;
    private SetupFlow.Question shown;
    private KeyboardView keyboard;
    private boolean started = false;

    SetupScreens(Scene scene, Parent main, Node mainFocus, Predicate<String> send) {
        this.scene = scene;
        this.main = main;
        this.mainFocus = mainFocus;
        this.send = send;
    }

    /** Begin showing questions. Events given before this are remembered. */
    void start() {
        started = true;
        update();
    }

    void event(Event event) {
        flow.event(event);
        update();
    }

    void clientGone() {
        flow.clientGone();
        update();
    }

    private void answered(Optional<String> entered) {
        shown = null;  // the same question again gets a fresh screen
        flow.answer(entered).ifPresent(send::test);
        update();
    }

    private void update() {
        if (!started) {
            return;
        }
        Optional<SetupFlow.Question> question = flow.question();
        if (question.isEmpty()) {
            discard();
            if (scene.getRoot() != main) {
                scene.setRoot(main);
                mainFocus.requestFocus();
            }
        } else if (!question.get().equals(shown)) {
            discard();
            shown = question.get();
            keyboard = new KeyboardView(shown.title(), shown.secret(), shown.seconds(), this::answered);
            scene.setRoot(keyboard);
            keyboard.requestFocus();
        }
    }

    // a replaced screen's countdown must not answer for the new one
    private void discard() {
        if (keyboard != null) {
            keyboard.close();
            keyboard = null;
        }
        shown = null;
    }
}

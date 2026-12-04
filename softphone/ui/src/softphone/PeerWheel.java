package softphone;

import javafx.css.PseudoClass;
import javafx.geometry.Pos;
import javafx.scene.control.Label;
import javafx.scene.input.KeyCode;
import javafx.scene.input.KeyEvent;
import javafx.scene.input.MouseButton;
import javafx.scene.input.MouseEvent;
import javafx.scene.layout.VBox;

import java.util.List;
import java.util.Optional;

/**
 * The wheel, used like a BlackBerry thumb wheel: roll to move, press to choose.
 * Rolling is the scroll wheel or the arrow keys; pressing is the middle button
 * or Enter. Dragging and clicking a row also move it.
 * What a press does is up to the view: call, or hang up during a call.
 */
public final class PeerWheel extends VBox {
    private static final int SIDE = 2;  // rows shown above and below the selection
    private static final double ROW = 36;

    private final WheelModel model = new WheelModel();
    private final Label[] rows = new Label[2 * SIDE + 1];
    private boolean choiceReplaced = false;
    private double scrolled = 0;
    private double dragFrom = 0;
    private boolean locked = false;
    private boolean enterHeld = false;
    private boolean dragged = false;
    private Runnable onPress = () -> { };

    public PeerWheel() {
        getStyleClass().add("wheel");
        setAlignment(Pos.CENTER);
        setFocusTraversable(true);
        for (int i = 0; i < rows.length; i++) {
            int offset = i - SIDE;
            Label row = new Label();
            row.setMinHeight(ROW);
            row.setPrefHeight(ROW);
            row.setMaxWidth(Double.MAX_VALUE);
            row.setAlignment(Pos.CENTER);
            row.setMnemonicParsing(false);
            row.getStyleClass().addAll("row", "row-" + Math.abs(offset));
            row.setOnMouseClicked(e -> {
                if (e.getButton() == MouseButton.PRIMARY && !dragged && model.at(offset).isPresent()) {
                    turn(offset);
                }
            });
            rows[i] = row;
            getChildren().add(row);
        }
        setOnScroll(e -> {
            // a wheel notch moves one row; smooth devices one per row height
            double delta = e.isInertia() ? 0 : e.getDeltaY();
            int steps;
            if (Math.abs(delta) >= ROW) {
                steps = (int) Math.signum(delta);
                scrolled = 0;
            } else {
                scrolled += delta;
                steps = (int) (scrolled / ROW);
                scrolled -= steps * ROW;
            }
            if (steps != 0) {
                turn(-steps);
            }
            e.consume();
        });
        setOnMousePressed(e -> {
            requestFocus();
            dragFrom = e.getY();
            dragged = false;
        });
        setOnMouseDragged(e -> {
            int steps = (int) ((e.getY() - dragFrom) / ROW);
            if (steps != 0) {
                dragFrom += steps * ROW;
                dragged = true;
                turn(-steps);
            }
        });
        addEventHandler(MouseEvent.MOUSE_CLICKED, e -> {
            if (e.getButton() == MouseButton.MIDDLE) {
                press();
            }
        });
        addEventHandler(KeyEvent.KEY_PRESSED, e -> {
            switch (e.getCode()) {
                case UP -> turn(-1);
                case DOWN -> turn(1);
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
        });
        addEventHandler(KeyEvent.KEY_RELEASED, e -> {
            if (e.getCode() == KeyCode.ENTER) {
                enterHeld = false;
            }
        });
        show();
    }

    /** While locked the wheel cannot be turned, but can still be pressed. */
    public void setLocked(boolean lock) {
        locked = lock;
        pseudoClassStateChanged(PseudoClass.getPseudoClass("locked"), lock);
    }

    /** What pressing the wheel does. */
    public void setOnPress(Runnable action) {
        onPress = action;
    }

    private void press() {
        onPress.run();
    }

    public void setPeers(List<Peer> peers) {
        Optional<String> before = model.selected().map(Peer::uri);
        model.setPeers(peers);
        if (before.isPresent() && !before.equals(model.selected().map(Peer::uri))) {
            choiceReplaced = true;
        }
        show();
    }

    /**
     * True, once, if a new list put someone else under the wheel and the wheel
     * has not been moved since: the user may not have seen it yet.
     */
    public boolean takeChoiceReplaced() {
        boolean replaced = choiceReplaced;
        choiceReplaced = false;
        return replaced;
    }

    public Optional<Peer> selected() {
        return model.selected();
    }

    private void turn(int steps) {
        if (!locked) {
            model.move(steps);
            choiceReplaced = false;
            show();
        }
    }

    private void show() {
        for (int i = 0; i < rows.length; i++) {
            rows[i].setText(model.at(i - SIDE).map(Peer::name).orElse(""));
        }
    }
}

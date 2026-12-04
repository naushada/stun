package softphone;

import javafx.geometry.Pos;
import javafx.scene.control.Label;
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
 */
public final class PeerWheel extends VBox {
    private static final int SIDE = 2;  // rows shown above and below the selection
    private static final double ROW = 36;

    private final WheelModel model = new WheelModel();
    private final Label[] rows = new Label[2 * SIDE + 1];
    private double scrolled = 0;
    private double dragFrom = 0;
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
                case ENTER -> press();
                default -> {
                    return;
                }
            }
            e.consume();
        });
        show();
    }

    /** What pressing the wheel does. */
    public void setOnPress(Runnable action) {
        onPress = action;
    }

    private void press() {
        if (!isDisabled()) {
            onPress.run();
        }
    }

    public void setPeers(List<Peer> peers) {
        model.setPeers(peers);
        show();
    }

    public Optional<Peer> selected() {
        return model.selected();
    }

    private void turn(int steps) {
        if (!isDisabled()) {
            model.move(steps);
            show();
        }
    }

    private void show() {
        for (int i = 0; i < rows.length; i++) {
            rows[i].setText(model.at(i - SIDE).map(Peer::name).orElse(""));
        }
    }
}

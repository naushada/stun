package softphone;

import javafx.geometry.Insets;
import javafx.geometry.Pos;
import javafx.scene.control.Button;
import javafx.scene.control.Label;
import javafx.scene.layout.HBox;
import javafx.scene.layout.Priority;
import javafx.scene.layout.VBox;

import java.util.List;
import java.util.function.LongSupplier;
import java.util.function.Predicate;

/** The window's contents. Use on the JavaFX thread. */
public final class SoftphoneView extends VBox {
    final Label device = new Label();  // an enrolled device's name
    final Label status = new Label();
    final Label notice = new Label();
    final Label hint = new Label();
    final PeerWheel wheel = new PeerWheel();
    final Button call = new Button("Call");
    final Button disconnect = new Button("Disconnect");

    private final CallModel model = new CallModel();
    private final Predicate<String> send;

    // presses closer than this to the last change are bounce or a double press
    private static final long SETTLE_NANOS = 1_000_000_000L;

    LongSupplier clock = System::nanoTime;  // replaced by tests
    private Long changedAt;  // when a call was last started or ended

    private List<Peer> waiting;  // a new list that arrived during a call

    /** @param send sends a command line to the SIP client; false if it could not */
    public SoftphoneView(Predicate<String> send) {
        this.send = send;
        getStyleClass().add("softphone");
        setSpacing(10);
        setPadding(new Insets(12));
        setAlignment(Pos.CENTER);

        device.getStyleClass().add("hint");
        device.setMnemonicParsing(false);
        setName("");
        status.getStyleClass().add("status");
        status.setMnemonicParsing(false);
        notice.getStyleClass().add("notice");
        hint.getStyleClass().add("hint");
        call.getStyleClass().add("call");
        disconnect.getStyleClass().add("disconnect");
        for (Button b : new Button[] {call, disconnect}) {
            b.setMaxWidth(Double.MAX_VALUE);
            b.setPrefWidth(0);  // so both share the width equally
            b.setFocusTraversable(false);  // keys stay with the wheel
            b.setMinHeight(48);  // big enough for a finger
            HBox.setHgrow(b, Priority.ALWAYS);
        }
        HBox buttons = new HBox(12, call, disconnect);
        VBox.setVgrow(wheel, Priority.ALWAYS);
        getChildren().addAll(device, status, wheel, notice, hint, buttons);

        call.setOnAction(e -> {
            if (wheel.takeChoiceReplaced()) {
                notice("The list changed: check the name and call again");
                return;
            }
            wheel.selected().ifPresent(peer -> model.call(peer.uri()).ifPresent(this::command));
        });
        wheel.setOnPress(this::pressed);
        disconnect.setOnAction(e -> model.disconnect().ifPresent(this::command));
        notice("Loading peers");
        refresh();
    }

    // The wheel's press: call when idle, hang up during a call. (fire() does
    // nothing while its button is disabled.)
    private void pressed() {
        if (changedAt != null && clock.getAsLong() - changedAt < SETTLE_NANOS) {
            return;
        }
        (model.state() == CallModel.State.IDLE ? call : disconnect).fire();
    }

    public void apply(Event event) {
        boolean wasIdle = model.state() == CallModel.State.IDLE;
        model.apply(event);
        if (!wasIdle && model.state() == CallModel.State.IDLE) {
            changedAt = clock.getAsLong();
        }
        refresh();
    }

    /** The device's name above the status; "" hides it. */
    public void setName(String name) {
        device.setText(name);
        device.setVisible(!name.isEmpty());
        device.setManaged(!name.isEmpty());
    }

    boolean callActive() {
        return model.state() != CallModel.State.IDLE;
    }

    public void clientGone() {
        model.clientGone();
        refresh();
    }

    public void setPeers(List<Peer> peers) {
        waiting = peers;
        notice(peers.isEmpty() ? "No peers in the list" : "");
        refresh();
    }

    /** A message under the wheel; "" hides it. */
    public void notice(String text) {
        notice.setText(text);
        notice.setVisible(!text.isEmpty());
        notice.setManaged(!text.isEmpty());
    }

    private void command(String line) {
        changedAt = clock.getAsLong();
        if (!send.test(line)) {
            model.clientGone();
        }
        refresh();
    }

    private void refresh() {
        // during a call the wheel keeps showing who is on the line
        if (waiting != null && model.state() == CallModel.State.IDLE) {
            wheel.setPeers(waiting);
            waiting = null;
        }
        status.setText(model.status());
        call.setDisable(!model.canCall() || wheel.selected().isEmpty());
        disconnect.setDisable(!model.canDisconnect());
        // the choice is fixed while a call is on
        wheel.setLocked(model.state() != CallModel.State.IDLE);
        hint.setText(model.canDisconnect() ? "Press the wheel to hang up"
                : call.isDisable() ? "" : "Press the wheel to call");
    }
}

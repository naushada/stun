package softphone;

import javafx.geometry.Insets;
import javafx.geometry.Pos;
import javafx.scene.control.Button;
import javafx.scene.control.Label;
import javafx.scene.layout.HBox;
import javafx.scene.layout.Priority;
import javafx.scene.layout.VBox;

import java.util.List;
import java.util.function.Predicate;

/** The window's contents. Use on the JavaFX thread. */
public final class SoftphoneView extends VBox {
    final Label status = new Label();
    final Label notice = new Label();
    final PeerWheel wheel = new PeerWheel();
    final Button call = new Button("Call");
    final Button disconnect = new Button("Disconnect");

    private final CallModel model = new CallModel();
    private final Predicate<String> send;

    /** @param send sends a command line to the SIP client; false if it could not */
    public SoftphoneView(Predicate<String> send) {
        this.send = send;
        getStyleClass().add("softphone");
        setSpacing(10);
        setPadding(new Insets(12));
        setAlignment(Pos.CENTER);

        status.getStyleClass().add("status");
        status.setMnemonicParsing(false);
        notice.getStyleClass().add("notice");
        call.getStyleClass().add("call");
        disconnect.getStyleClass().add("disconnect");
        for (Button b : new Button[] {call, disconnect}) {
            b.setMaxWidth(Double.MAX_VALUE);
            b.setPrefWidth(0);  // so both share the width equally
            b.setMinHeight(48);  // big enough for a finger
            HBox.setHgrow(b, Priority.ALWAYS);
        }
        HBox buttons = new HBox(12, call, disconnect);
        VBox.setVgrow(wheel, Priority.ALWAYS);
        getChildren().addAll(status, wheel, notice, buttons);

        call.setOnAction(e -> wheel.selected()
                .ifPresent(peer -> model.call(peer.uri()).ifPresent(this::command)));
        wheel.setOnPress(call::fire);  // does nothing while Call is disabled
        disconnect.setOnAction(e -> model.disconnect().ifPresent(this::command));
        notice("Loading peers");
        refresh();
    }

    public void apply(Event event) {
        model.apply(event);
        refresh();
    }

    public void clientGone() {
        model.clientGone();
        refresh();
    }

    public void setPeers(List<Peer> peers) {
        wheel.setPeers(peers);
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
        if (!send.test(line)) {
            model.clientGone();
        }
        refresh();
    }

    private void refresh() {
        status.setText(model.status());
        call.setDisable(!model.canCall() || wheel.selected().isEmpty());
        disconnect.setDisable(!model.canDisconnect());
        // the choice is fixed while a call is on
        wheel.setDisable(model.state() != CallModel.State.IDLE);
    }
}

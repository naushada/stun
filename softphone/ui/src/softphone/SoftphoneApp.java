package softphone;

import javafx.application.Application;
import javafx.application.Platform;
import javafx.scene.Scene;
import javafx.stage.Stage;

import java.io.FileDescriptor;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.net.URI;
import java.time.Duration;
import java.util.List;

/**
 * The softphone window. Run under softphone-launcher: events arrive on stdin,
 * commands leave on stdout. The peer list URL is the first argument, or
 * SOFTPHONE_PEERS_URL. Optional: SOFTPHONE_PEERS_USER and
 * SOFTPHONE_PEERS_PASSWORD (login), SOFTPHONE_PEERS_REFRESH (seconds) and
 * SOFTPHONE_SELF (own SIP address, left out of the list), SOFTPHONE_SETUP=1
 * (ask for the SIP login at startup; the client needs account_file),
 * SOFTPHONE_WIFI (the wifi-helper command: show the Wi-Fi screen first).
 */
public final class SoftphoneApp extends Application {
    private static final Duration FETCH_TIMEOUT = Duration.ofSeconds(5);
    private static final Duration FIRST_RETRY = Duration.ofSeconds(5);
    private static final Duration LONGEST_RETRY = Duration.ofMinutes(5);

    private static URI peersUrl;
    private ClientLink link;

    public static void main(String[] args) {
        String url = args.length > 0 ? args[0] : System.getenv("SOFTPHONE_PEERS_URL");
        if (url == null || url.isBlank()) {
            System.err.println("usage: softphone <peer list URL>   (or set SOFTPHONE_PEERS_URL)");
            System.exit(2);
        }
        peersUrl = URI.create(url);
        launch(args);
    }

    @Override
    public void start(Stage stage) {
        // stdout carries commands only: send anything else printed to stderr
        var commands = new FileOutputStream(FileDescriptor.out);
        System.setOut(System.err);

        SoftphoneView[] view = new SoftphoneView[1];
        SetupScreens[] setup = new SetupScreens[1];
        link = new ClientLink(new FileInputStream(FileDescriptor.in), commands, new ClientLink.Listener() {
            @Override
            public void onEvent(Event event) {
                Platform.runLater(() -> {
                    view[0].apply(event);
                    if (setup[0] != null) {
                        setup[0].event(event);
                    }
                });
            }

            @Override
            public void onClosed() {
                Platform.runLater(() -> {
                    view[0].clientGone();
                    if (setup[0] != null) {
                        setup[0].clientGone();
                    }
                });
            }
        });
        view[0] = new SoftphoneView(link::send);

        Scene scene = new Scene(view[0], 480, 360);
        scene.getStylesheets().add(SoftphoneApp.class.getResource("softphone.css").toExternalForm());
        stage.setTitle("Softphone");
        stage.setScene(scene);
        stage.setMinWidth(320);
        stage.setMinHeight(360);
        stage.show();
        view[0].wheel.requestFocus();
        // on a device: ask for Wi-Fi, then the SIP login, at every power-on
        if ("1".equals(System.getenv("SOFTPHONE_SETUP"))) {
            setup[0] = new SetupScreens(scene, view[0], view[0].wheel, link::send);
        }
        Runnable afterWifi = () -> {
            if (setup[0] != null) {
                setup[0].start();
            }
            if (scene.getRoot() != view[0] && setup[0] == null) {
                scene.setRoot(view[0]);
                view[0].wheel.requestFocus();
            }
        };
        String wifi = System.getenv("SOFTPHONE_WIFI");
        if (wifi == null || wifi.isBlank()) {
            afterWifi.run();
        } else {
            new WifiScreens(scene, afterWifi).start(List.of(wifi.trim().split("\\s+")));
        }

        link.start();
        Thread loader = new Thread(() -> loadPeers(view[0]), "peer-list");
        loader.setDaemon(true);
        loader.start();
    }

    @Override
    public void stop() {
        link.send("QUIT");  // the client hangs up and unregisters
    }

    private static void loadPeers(SoftphoneView view) {
        String user = System.getenv("SOFTPHONE_PEERS_USER");
        String password = System.getenv("SOFTPHONE_PEERS_PASSWORD");
        PeerList.Login login = user == null || password == null ? null : new PeerList.Login(user, password);
        String self = System.getenv("SOFTPHONE_SELF");
        new PeerRefresher(
                () -> PeerList.without(PeerList.fetch(peersUrl, FETCH_TIMEOUT, login), self),
                new PeerRefresher.Listener() {
                    @Override
                    public void onPeers(List<Peer> peers) {
                        Platform.runLater(() -> view.setPeers(peers));
                    }

                    @Override
                    public void onProblem(String message) {
                        Platform.runLater(() -> view.notice(message));
                    }
                },
                refreshInterval(), FIRST_RETRY, LONGEST_RETRY).run();
    }

    // SOFTPHONE_PEERS_REFRESH in seconds: default 30, at least 5.
    private static Duration refreshInterval() {
        String value = System.getenv("SOFTPHONE_PEERS_REFRESH");
        long seconds = value != null && value.matches("[0-9]{1,6}") ? Long.parseLong(value) : 30;
        return Duration.ofSeconds(Math.max(5, seconds));
    }
}

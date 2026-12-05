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
 * SOFTPHONE_WIFI (the wifi-helper command: show the Wi-Fi screen first),
 * SOFTPHONE_ENROL (the enrolment server, https://name: ask for an activation
 * code instead of a SIP login, and use the device's own peer list; the URL
 * argument and SOFTPHONE_SETUP are then not needed), SOFTPHONE_SERIAL (instead
 * of the Raspberry Pi's serial number).
 */
public final class SoftphoneApp extends Application {
    private static final Duration FETCH_TIMEOUT = Duration.ofSeconds(5);
    private static final Duration FIRST_RETRY = Duration.ofSeconds(5);
    private static final Duration LONGEST_RETRY = Duration.ofMinutes(5);

    private static URI peersUrl;      // null only with enrolment
    private static URI enrolServer;   // null = no enrolment
    private static String serial;
    private EnrolRunner enrol;
    private ClientLink link;
    private PeerSource source;

    public static void main(String[] args) {
        String url = args.length > 0 ? args[0] : System.getenv("SOFTPHONE_PEERS_URL");
        String server = System.getenv("SOFTPHONE_ENROL");
        if (server != null && !server.isBlank()) {
            enrolServer = URI.create(server.strip());
            serial = System.getenv("SOFTPHONE_SERIAL");
            if (serial == null) {
                serial = Enrolment.serial(Enrolment.PI_SERIAL).orElse(null);
            }
            if (!Enrolment.allowed(enrolServer) || serial == null) {
                System.err.println("softphone: enrolment needs an https server and a serial number");
                System.exit(2);
            }
        }
        if (url != null && !url.isBlank()) {
            peersUrl = URI.create(url);
        } else if (enrolServer == null) {
            System.err.println("usage: softphone <peer list URL>   (or set SOFTPHONE_PEERS_URL)");
            System.exit(2);
        }
        launch(args);
    }

    @Override
    public void start(Stage stage) {
        // stdout carries commands only: send anything else printed to stderr
        var commands = new FileOutputStream(FileDescriptor.out);
        System.setOut(System.err);

        SoftphoneView[] view = new SoftphoneView[1];
        SetupScreens[] setup = new SetupScreens[1];
        EnrolScreens[] screens = new EnrolScreens[1];
        link = new ClientLink(new FileInputStream(FileDescriptor.in), commands, new ClientLink.Listener() {
            @Override
            public void onEvent(Event event) {
                if (enrol != null) {
                    enrol.event(event);
                }
                Platform.runLater(() -> {
                    view[0].apply(event);
                    if (screens[0] != null) {
                        screens[0].update();
                    }
                    if (setup[0] != null) {
                        setup[0].event(event);
                    }
                });
            }

            @Override
            public void onClosed() {
                Platform.runLater(() -> {
                    view[0].clientGone();
                    if (screens[0] != null) {
                        screens[0].clientGone();
                    }
                    if (setup[0] != null) {
                        setup[0].clientGone();
                    }
                });
            }
        });
        view[0] = new SoftphoneView(link::send);
        PeerRefresher refresher = refresher(view[0]);

        Scene scene = new Scene(view[0], 480, 360);
        scene.getStylesheets().add(SoftphoneApp.class.getResource("softphone.css").toExternalForm());
        stage.setTitle("Softphone");
        stage.setScene(scene);
        stage.setMinWidth(320);
        stage.setMinHeight(360);
        stage.show();
        view[0].wheel.requestFocus();
        // on a device: ask for Wi-Fi, then the SIP login, at every power-on
        if (enrolServer != null) {
            screens[0] = new EnrolScreens(scene, view[0], view[0].wheel, view[0]::callActive,
                    entered -> enrol.code(entered));
            enrol = new EnrolRunner(new Enrolment(enrolServer, FETCH_TIMEOUT), serial, link::send, flow -> {
                // read on the enrolment thread, show on the JavaFX one
                var status = flow.status();
                boolean usable = flow.usable();
                String message = flow.message();
                String name = flow.name();
                String listPassword = flow.listPassword();
                if (!listPassword.isEmpty() && source.use(listPassword)) {
                    refresher.refreshNow();
                }
                Platform.runLater(() -> {
                    view[0].setName(usable ? name : "");
                    screens[0].state(status, usable, message);
                });
            });
        } else if ("1".equals(System.getenv("SOFTPHONE_SETUP"))) {
            setup[0] = new SetupScreens(scene, view[0], view[0].wheel, link::send);
        }
        Runnable afterWifi = () -> {
            if (screens[0] != null) {
                screens[0].start();
                return;
            }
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
            new WifiScreens(scene, enrolServer != null, afterWifi).start(List.of(wifi.trim().split("\\s+")));
        }

        link.start();
        Thread loader = new Thread(refresher, "peer-list");
        loader.setDaemon(true);
        loader.start();
    }

    @Override
    public void stop() {
        if (enrol != null) {
            enrol.close();
        }
        link.send("QUIT");  // the client hangs up and unregisters
    }

    private PeerRefresher refresher(SoftphoneView view) {
        String user = System.getenv("SOFTPHONE_PEERS_USER");
        String password = System.getenv("SOFTPHONE_PEERS_PASSWORD");
        PeerList.Login login = user == null || password == null ? null : new PeerList.Login(user, password);
        String self = System.getenv("SOFTPHONE_SELF");
        source = new PeerSource(peersUrl, login, self, enrolServer, serial, FETCH_TIMEOUT);
        return new PeerRefresher(
                source,
                new PeerRefresher.Listener() {
                    @Override
                    public void onPeers(List<Peer> peers) {
                        if (source.ready()) {
                            Platform.runLater(() -> view.setPeers(peers));
                        }
                    }

                    @Override
                    public void onProblem(String message) {
                        Platform.runLater(() -> view.notice(message));
                    }
                },
                refreshInterval(), FIRST_RETRY, LONGEST_RETRY);
    }

    // SOFTPHONE_PEERS_REFRESH in seconds: default 30, at least 5.
    private static Duration refreshInterval() {
        String value = System.getenv("SOFTPHONE_PEERS_REFRESH");
        long seconds = value != null && value.matches("[0-9]{1,6}") ? Long.parseLong(value) : 30;
        return Duration.ofSeconds(Math.max(5, seconds));
    }
}

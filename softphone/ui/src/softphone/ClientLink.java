package softphone;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.function.Consumer;

/** The pipes to the SIP client: events in, commands out. */
public final class ClientLink {
    /** Called on the reading thread: a UI must hand over to its own thread. */
    public interface Listener {
        void onEvent(Event event);

        /** No more events will come. Called once. */
        void onClosed();
    }

    private static final int MAX_LINE = 512;  // bytes, without the newline

    private final InputStream events;
    private final OutputStream commands;
    private final Consumer<String> lines;
    private final Runnable closed;

    public ClientLink(InputStream events, OutputStream commands, Listener listener) {
        this(events, commands, line -> EventParser.parse(line).ifPresent(listener::onEvent),
                listener::onClosed);
    }

    /** The same pipes with the lines left unparsed, as for wifi-helper. */
    ClientLink(InputStream events, OutputStream commands, Consumer<String> lines, Runnable closed) {
        this.events = events;
        this.commands = commands;
        this.lines = lines;
        this.closed = closed;
    }

    public void start() {
        Thread reader = new Thread(this::read, "sip-client-events");
        reader.setDaemon(true);
        reader.start();
    }

    /** False if the line could not be sent. */
    public synchronized boolean send(String line) {
        if (line.indexOf('\n') >= 0) {
            return false;
        }
        try {
            commands.write((line + "\n").getBytes(StandardCharsets.UTF_8));
            commands.flush();
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    private void read() {
        var line = new ByteArrayOutputStream();
        boolean tooLong = false;
        try (var in = new BufferedInputStream(events)) {
            for (int b; (b = in.read()) >= 0;) {
                if (b == '\n') {
                    if (!tooLong) {
                        lines.accept(line.toString(StandardCharsets.UTF_8));
                    }
                    line.reset();
                    tooLong = false;
                } else if (line.size() < MAX_LINE) {
                    line.write(b);
                } else {
                    tooLong = true;
                }
            }
        } catch (IOException e) {
            System.err.println("softphone: reading events failed: " + e.getMessage());
        } finally {
            closed.run();
        }
    }
}

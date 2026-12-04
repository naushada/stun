package softphone;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.PipedInputStream;
import java.io.PipedOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

public final class ClientLinkTest {
    private static int failures = 0;

    private static void check(boolean ok, String what) {
        if (!ok) {
            System.out.println("FAIL " + what);
            failures++;
        }
    }

    private static final class Recorder implements ClientLink.Listener {
        final BlockingQueue<String> got = new LinkedBlockingQueue<>();

        @Override
        public void onEvent(Event event) {
            got.add(event.type() + " " + event.code() + " " + event.text());
        }

        @Override
        public void onClosed() {
            got.add("closed");
        }

        String next() throws InterruptedException {
            String s = got.poll(3, TimeUnit.SECONDS);
            return s == null ? "(none)" : s;
        }
    }

    private static void next(Recorder r, String want) throws InterruptedException {
        String got = r.next();
        check(got.equals(want), "got [" + got + "], want [" + want + "]");
    }

    private static void write(OutputStream out, String text) throws IOException {
        out.write(text.getBytes(StandardCharsets.UTF_8));
        out.flush();
    }

    public static void main(String[] args) throws Exception {
        PipedOutputStream client = new PipedOutputStream();
        InputStream events = new PipedInputStream(client, 65536);
        ByteArrayOutputStream commands = new ByteArrayOutputStream();
        Recorder r = new Recorder();
        ClientLink link = new ClientLink(events, commands, r);
        link.start();

        write(client, "REGIS");
        write(client, "TERED\nRINGING\n");
        next(r, "REGISTERED 0 ");
        next(r, "RINGING 0 ");
        // lines outside the protocol are skipped; "\r" does not end a line
        write(client, "garbage\n\nCONNECTED\r\nENDED a\rERROR b\n");
        next(r, "ENDED 0 a\rERROR b");
        write(client, "ERROR " + "x".repeat(5000) + "\nENDED Zoë\n");
        next(r, "ENDED 0 Zoë");

        check(link.send("CALL sip:bob@h"), "send");
        check(link.send("HANGUP"), "send");
        check(!link.send("HANGUP\nQUIT"), "one line only");
        check(commands.toString(StandardCharsets.UTF_8).equals("CALL sip:bob@h\nHANGUP\n"), "commands " + commands);

        write(client, "RING");  // unfinished line, then the client dies
        client.close();
        next(r, "closed");
        check(r.got.poll(200, TimeUnit.MILLISECONDS) == null, "closed once, nothing after");

        // a client that no longer reads: send reports it instead of throwing
        OutputStream broken = new OutputStream() {
            @Override
            public void write(int b) throws IOException {
                throw new IOException("Broken pipe");
            }
        };
        ClientLink dead = new ClientLink(InputStream.nullInputStream(), broken, new Recorder());
        check(!dead.send("QUIT"), "broken pipe");

        if (failures > 0) System.exit(1);
        System.out.println("ClientLink: all tests passed");
    }
}

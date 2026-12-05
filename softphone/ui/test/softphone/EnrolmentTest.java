package softphone;

import com.sun.net.httpserver.HttpServer;

import java.io.IOException;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.URI;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.time.Duration;
import java.util.ArrayList;
import java.util.List;
import java.util.Optional;

public final class EnrolmentTest {
    private static int failures = 0;

    private static void check(boolean ok, String what) {
        if (!ok) {
            System.out.println("FAIL " + what);
            failures++;
        }
    }

    private static final String SERIAL = "10000000a1b2c3d4";
    private static final String CODE = "kmwfzrtqbn";
    private static final String GOOD = "{\"name\": \"Front desk\", \"sip_username\": \"" + SERIAL
            + "\", \"sip_password\": \"abc123abc123abc123abc123\", \"list_user\": \"" + SERIAL
            + "\", \"list_password\": \"zzz999zzz999zzz999zzz999\"}";

    // what the stand-in server answers next
    private static int status = 200;
    private static String body = GOOD;
    private static String retryAfter = null;
    private static long delayMillis = 0;
    private static final List<String> requests = new ArrayList<>();

    private static void serial() throws IOException {
        Path file = Files.createTempFile("serial", "");
        Files.writeString(file, "10000000A1B2C3D4\0");
        check(Enrolment.serial(file).equals(Optional.of(SERIAL)), "serial as the Pi gives it");
        for (String bad : new String[] {"", "\0", "xyz", "1234", "a".repeat(33), "10000000 a1b2"}) {
            Files.writeString(file, bad);
            check(Enrolment.serial(file).isEmpty(), "not a serial: " + bad);
        }
        Files.delete(file);
        check(Enrolment.serial(file).isEmpty(), "no file");
    }

    private static void codes() {
        check(Enrolment.validCode(CODE), "good code");
        for (String bad : new String[] {"", "short", CODE + "a", "KMWFZRTQBN", "kmwfzrtqb1",
                "kmwfzrtqbi", "kmwfzrtqbl", "kmwfzrtqbo", "kmwfz rtqb", null}) {
            check(!Enrolment.validCode(bad), "bad code " + bad);
        }
    }

    private static Enrolment.Result enrol(URI url) throws InterruptedException {
        return new Enrolment(url, Duration.ofMillis(1500)).enrol(SERIAL, CODE);
    }

    private static void answers(URI url) throws Exception {
        Enrolment.Result result = enrol(url);
        check(result instanceof Enrolment.Enrolled, "enrolled " + result);
        if (result instanceof Enrolment.Enrolled e) {
            check(e.name().equals("Front desk") && e.sipUser().equals(SERIAL)
                    && e.sipPassword().equals("abc123abc123abc123abc123")
                    && e.listUser().equals(SERIAL)
                    && e.listPassword().equals("zzz999zzz999zzz999zzz999"), "fields");
            check(!e.toString().contains("abc123") && !e.toString().contains("zzz999"),
                    "passwords stay out of toString");
        }
        check(requests.get(requests.size() - 1).equals("POST /enrol application/json "
                + "{\"serial\": \"" + SERIAL + "\", \"code\": \"" + CODE + "\"}"), "request " + requests);

        status = 403;
        body = "{\"error\": \"refused\"}";
        check(enrol(url) instanceof Enrolment.Refused, "refused");
        status = 429;
        retryAfter = "900";
        check(enrol(url).equals(new Enrolment.Wait(Duration.ofSeconds(900))), "wait");
        retryAfter = "nonsense";
        check(enrol(url).equals(new Enrolment.Wait(Duration.ofSeconds(60))), "wait, unclear how long");
        retryAfter = null;
        for (int code : new int[] {400, 404, 500, 502, 503, 301}) {
            status = code;
            check(enrol(url) instanceof Enrolment.Failed, "try later after " + code);
        }
        status = 200;
        for (String bad : new String[] {"", "<html>", "{}", "[]", GOOD.replace(SERIAL, "ffffffff"),
                GOOD.replace("abc123abc123abc123abc123", "with space"),
                GOOD.replace("abc123abc123abc123abc123", "a:b"),
                GOOD.replace("Front desk", ""), GOOD.replace("Front desk", "a\\nb"),
                GOOD.replace("list_password", "other"), GOOD + "x".repeat(5000)}) {
            body = bad;
            check(enrol(url) instanceof Enrolment.Failed,
                    "unusable reply " + bad.substring(0, Math.min(40, bad.length())));
        }
        body = GOOD;
        delayMillis = 4000;
        long start = System.nanoTime();
        check(enrol(url) instanceof Enrolment.Failed, "stalled");
        check(System.nanoTime() - start < 3_000_000_000L, "gave up in time");
        delayMillis = 0;
    }

    private static void confirming(URI url) throws Exception {
        Enrolment client = new Enrolment(url, Duration.ofMillis(1500));
        body = "{}";
        check(client.confirm(SERIAL, "abc123abc123abc123abc123") instanceof Enrolment.Confirmed, "confirmed");
        check(requests.get(requests.size() - 1).equals("POST /confirm application/json {\"serial\": \""
                + SERIAL + "\", \"sip_password\": \"abc123abc123abc123abc123\"}"), "confirm request");
        status = 403;
        check(client.confirm(SERIAL, "abc123abc123abc123abc123") instanceof Enrolment.Refused, "refused");
        status = 200;
        body = GOOD;
    }

    private static void nothingSent(URI url) throws Exception {
        int before = requests.size();
        Enrolment client = new Enrolment(url, Duration.ofMillis(500));
        check(client.enrol(SERIAL, "bad") instanceof Enrolment.Refused, "bad code");
        check(client.enrol("x\"y", CODE) instanceof Enrolment.Failed, "bad serial");
        check(client.confirm(SERIAL, "a\"b") instanceof Enrolment.Failed, "bad password");
        for (String other : new String[] {"http://example.invalid", "ftp://127.0.0.1", "file:///tmp"}) {
            Enrolment.Result r = new Enrolment(URI.create(other), Duration.ofMillis(500)).enrol(SERIAL, CODE);
            check(r instanceof Enrolment.Failed f && f.reason().contains("https"), "https only: " + other + " " + r);
        }
        check(requests.size() == before, "nothing was sent");
    }

    public static void main(String[] args) throws Exception {
        serial();
        codes();
        HttpServer server = HttpServer.create(new InetSocketAddress(InetAddress.getByName("127.0.0.1"), 0), 0);
        server.createContext("/", exchange -> {
            String sent = new String(exchange.getRequestBody().readAllBytes(), StandardCharsets.UTF_8);
            requests.add(exchange.getRequestMethod() + " " + exchange.getRequestURI().getPath() + " "
                    + exchange.getRequestHeaders().getFirst("Content-Type") + " " + sent);
            try {
                Thread.sleep(delayMillis);
            } catch (InterruptedException e) {
                return;
            }
            if (retryAfter != null) {
                exchange.getResponseHeaders().set("Retry-After", retryAfter);
            }
            byte[] bytes = body.getBytes(StandardCharsets.UTF_8);
            exchange.sendResponseHeaders(status, bytes.length == 0 ? -1 : bytes.length);
            exchange.getResponseBody().write(bytes);
            exchange.close();
        });
        server.setExecutor(java.util.concurrent.Executors.newCachedThreadPool(r -> {
            Thread t = new Thread(r);
            t.setDaemon(true);
            return t;
        }));
        server.start();
        URI url = URI.create("http://127.0.0.1:" + server.getAddress().getPort());
        answers(url);
        confirming(url);
        nothingSent(url);
        server.stop(0);
        check(enrol(url) instanceof Enrolment.Failed, "no server");
        if (failures > 0) System.exit(1);
        System.out.println("Enrolment: all tests passed");
    }
}

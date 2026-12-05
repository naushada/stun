package softphone;

import java.io.IOException;
import java.net.URI;
import java.net.http.HttpClient;
import java.net.http.HttpRequest;
import java.net.http.HttpResponse;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.time.Duration;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Optional;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The device's side of enrolment (softphone/ENROLLMENT.md): trade the serial
 * and activation code for the device's logins. Blocking: not for the UI thread.
 */
public final class Enrolment {
    /** Where a Raspberry Pi gives its serial number. */
    public static final Path PI_SERIAL = Path.of("/proc/device-tree/serial-number");

    public sealed interface Result {
    }

    public record Enrolled(String name, String sipUser, String sipPassword, String listUser,
            String listPassword) implements Result {
        @Override
        public String toString() {
            return "Enrolled[name=" + name + ", sipUser=" + sipUser + "]";  // never the passwords
        }
    }

    public record Confirmed() implements Result {
    }

    /** The code (or login) is not accepted: ask the user. */
    public record Refused() implements Result {
    }

    /** Too many attempts: send nothing for this long. */
    public record Wait(Duration time) implements Result {
    }

    /** No answer that can be used: try again later. */
    public record Failed(String reason) implements Result {
    }

    private static final int MAX_REPLY = 4096;  // bytes
    private static final Pattern SERIAL = Pattern.compile("[0-9a-f]{8,32}");
    private static final Pattern CODE = Pattern.compile("[a-hjkm-np-z]{10}");  // no i, l, o
    // what the SIP client and the list login can carry
    private static final Pattern PASSWORD = Pattern.compile("[a-zA-Z0-9]{8,64}");
    private static final Pattern NAME = Pattern.compile("[ !#-\\[\\]-~]{1,32}");
    // the replies are flat objects of plain strings: nothing needs escaping
    private static final String MEMBER = "\"([a-z_]+)\"\\s*:\\s*\"([^\"\\\\\\x00-\\x1F]*)\"";
    private static final Pattern OBJECT =
            Pattern.compile("\\s*\\{\\s*(?:" + MEMBER + "(?:\\s*,\\s*" + MEMBER + ")*)?\\s*\\}\\s*");

    private final URI server;
    private final Duration timeout;

    /** @param server such as https://name.example, without a path */
    public Enrolment(URI server, Duration timeout) {
        this.server = server;
        this.timeout = timeout;
    }

    public static Optional<String> serial(Path file) {
        try {
            String text = Files.readString(file, StandardCharsets.ISO_8859_1)
                    .replace("\0", "").strip().toLowerCase(Locale.ROOT);
            return Optional.of(text).filter(t -> SERIAL.matcher(t).matches());
        } catch (IOException e) {
            return Optional.empty();
        }
    }

    public static boolean validCode(String code) {
        return code != null && CODE.matcher(code).matches();
    }

    public Result enrol(String serial, String code) throws InterruptedException {
        if (!validCode(code)) {
            return new Refused();  // no need to ask the server
        }
        if (!SERIAL.matcher(serial).matches()) {
            return new Failed("this device has no usable serial number");
        }
        return post("/enrol", "{\"serial\": \"" + serial + "\", \"code\": \"" + code + "\"}",
                reply -> logins(serial, reply));
    }

    /** The logins are saved: the code may now stop working. */
    public Result confirm(String serial, String sipPassword) throws InterruptedException {
        if (!SERIAL.matcher(serial).matches() || !PASSWORD.matcher(sipPassword).matches()) {
            return new Failed("nothing sensible to confirm");
        }
        return post("/confirm",
                "{\"serial\": \"" + serial + "\", \"sip_password\": \"" + sipPassword + "\"}",
                reply -> new Confirmed());
    }

    private interface Reader {
        Result read(Map<String, String> reply);
    }

    private static Result logins(String serial, Map<String, String> reply) {
        String name = reply.getOrDefault("name", "");
        String sipPassword = reply.getOrDefault("sip_password", "");
        String listPassword = reply.getOrDefault("list_password", "");
        if (!NAME.matcher(name).matches() || !serial.equals(reply.get("sip_username"))
                || !serial.equals(reply.get("list_user"))
                || !PASSWORD.matcher(sipPassword).matches()
                || !PASSWORD.matcher(listPassword).matches()) {
            return new Failed("the server's reply is not usable");
        }
        return new Enrolled(name, serial, sipPassword, serial, listPassword);
    }

    /** https, or plain http to this machine (tests): secrets go there. */
    public static boolean allowed(URI server) {
        boolean local = List.of("localhost", "127.0.0.1", "[::1]")
                .contains(String.valueOf(server.getHost()));
        return "https".equals(server.getScheme()) || ("http".equals(server.getScheme()) && local);
    }

    private Result post(String path, String json, Reader reader) throws InterruptedException {
        if (!allowed(server)) {
            return new Failed("enrolment needs https");
        }
        var request = HttpRequest.newBuilder(server.resolve(path))
                .header("Content-Type", "application/json")
                .POST(HttpRequest.BodyPublishers.ofString(json))
                .build();
        // redirects are not followed (the default): secrets go to this server only
        try (HttpClient client = HttpClient.newBuilder().connectTimeout(timeout).build()) {
            var future = client.sendAsync(request, HttpResponse.BodyHandlers.ofInputStream())
                    .thenApplyAsync(response -> answer(response, reader));
            try {
                return future.get(timeout.toMillis(), TimeUnit.MILLISECONDS);
            } catch (TimeoutException e) {
                return new Failed("no answer from the server");
            } catch (ExecutionException e) {
                return new Failed("cannot reach the server");
            } finally {
                future.cancel(true);
                client.shutdownNow();  // close() would otherwise wait for a stalled reply
            }
        }
    }

    private static Result answer(HttpResponse<java.io.InputStream> response, Reader reader) {
        try (var body = response.body()) {
            switch (response.statusCode()) {
                case 200 -> {
                    byte[] bytes = body.readNBytes(MAX_REPLY + 1);
                    String text = new String(bytes, StandardCharsets.UTF_8);
                    if (bytes.length > MAX_REPLY || !OBJECT.matcher(text).matches()) {
                        return new Failed("the server's reply is not usable");
                    }
                    Map<String, String> reply = new HashMap<>();
                    Matcher member = Pattern.compile(MEMBER).matcher(text);
                    while (member.find()) {
                        reply.put(member.group(1), member.group(2));
                    }
                    return reader.read(reply);
                }
                case 403 -> {
                    return new Refused();
                }
                case 429 -> {
                    String after = response.headers().firstValue("Retry-After").orElse("");
                    long seconds = after.matches("[0-9]{1,5}") ? Long.parseLong(after) : 60;
                    return new Wait(Duration.ofSeconds(Math.max(1, seconds)));
                }
                default -> {
                    return new Failed("the server answered " + response.statusCode());
                }
            }
        } catch (IOException e) {
            return new Failed("the reply broke off");
        }
    }
}

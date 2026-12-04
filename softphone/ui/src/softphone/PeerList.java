package softphone;

import java.io.IOException;
import java.net.URI;
import java.net.http.HttpClient;
import java.net.http.HttpRequest;
import java.net.http.HttpResponse;
import java.nio.charset.StandardCharsets;
import java.time.Duration;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.Future;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The peers to show, from plain UTF-8 text with one "sip-uri name" per line
 * (softphone/SPEC.md). Lines that do not fit are left out.
 */
public final class PeerList {
    public static final int MAX_PEERS = 500;
    public static final int MAX_BYTES = 64 * 1024;

    private static final Pattern LINE = Pattern.compile("(sip:[^\\x00-\\x20\\x7F]+) +([^\\x00-\\x1F\\x7F]+)");

    private PeerList() {
    }

    /** HTTP basic authentication. */
    public record Login(String user, String password) {
        @Override
        public String toString() {
            return "Login[user=" + user + "]";  // never the password
        }
    }

    /** The server did not accept the login. */
    public static final class RefusedException extends IOException {
        private static final long serialVersionUID = 1L;

        public RefusedException(String message) {
            super(message);
        }
    }

    /** The list without {@code self}, compared by user and host (ports do not matter). */
    public static List<Peer> without(List<Peer> peers, String self) {
        if (self == null || self.isBlank()) {
            return peers;
        }
        String me = userAtHost(self);
        return peers.stream().filter(p -> !userAtHost(p.uri()).equals(me)).toList();
    }

    private static String userAtHost(String uri) {
        String rest = uri.startsWith("sip:") ? uri.substring(4) : uri;
        rest = rest.split("[;?]", 2)[0];
        int at = rest.lastIndexOf('@');
        String host = rest.substring(at + 1).replaceFirst(":[0-9]*$", "");
        return rest.substring(0, at + 1) + host.toLowerCase(java.util.Locale.ROOT);
    }

    public static List<Peer> parse(String text) {
        var peers = new LinkedHashMap<String, Peer>();
        if (text.startsWith("﻿")) {
            text = text.substring(1);
        }
        for (String line : text.split("\n")) {
            if (line.endsWith("\r")) {
                line = line.substring(0, line.length() - 1);
            }
            Matcher m = LINE.matcher(line);
            if (m.matches() && !m.group(2).isBlank() && peers.size() < MAX_PEERS) {
                peers.putIfAbsent(m.group(1), new Peer(m.group(1), m.group(2).strip()));
            }
        }
        return new ArrayList<>(peers.values());
    }

    /** Blocking: do not call on the UI thread. {@code timeout} covers the whole query. */
    public static List<Peer> fetch(URI url, Duration timeout) throws IOException, InterruptedException {
        return fetch(url, timeout, null);
    }

    /** As above, with a login; null = none. A login needs https, except to this machine. */
    public static List<Peer> fetch(URI url, Duration timeout, Login login)
            throws IOException, InterruptedException {
        String scheme = url.getScheme();
        if (!"http".equals(scheme) && !"https".equals(scheme)) {
            throw new IOException("peer list URL must be http or https");
        }
        var request = HttpRequest.newBuilder(url);
        if (login != null) {
            boolean local = List.of("localhost", "127.0.0.1", "[::1]").contains(String.valueOf(url.getHost()));
            if (!"https".equals(scheme) && !local) {
                throw new IOException("a peer list login needs https");
            }
            byte[] pair = (login.user() + ":" + login.password()).getBytes(StandardCharsets.UTF_8);
            request.header("Authorization", "Basic " + java.util.Base64.getEncoder().encodeToString(pair));
        }
        try (HttpClient client = HttpClient.newBuilder().connectTimeout(timeout).build()) {
            Future<List<Peer>> result = client
                    .sendAsync(request.build(), HttpResponse.BodyHandlers.ofInputStream())
                    .thenApplyAsync(PeerList::read);
            try {
                return result.get(timeout.toMillis(), TimeUnit.MILLISECONDS);
            } catch (TimeoutException e) {
                throw new IOException("peer list query timed out", e);
            } catch (ExecutionException e) {
                if (e.getCause() instanceof java.io.UncheckedIOException u
                        && u.getCause() instanceof RefusedException refused) {
                    throw refused;
                }
                throw new IOException("peer list query failed: " + e.getCause().getMessage(), e);
            } finally {
                result.cancel(true);
                client.shutdownNow();  // close() would otherwise wait for a stalled reply
            }
        }
    }

    private static List<Peer> read(HttpResponse<java.io.InputStream> response) {
        try (var body = response.body()) {
            if (response.statusCode() == 401 || response.statusCode() == 403) {
                throw new java.io.UncheckedIOException(
                        new RefusedException("HTTP " + response.statusCode()));
            }
            if (response.statusCode() != 200) {
                throw new java.io.UncheckedIOException(new IOException("HTTP " + response.statusCode()));
            }
            byte[] bytes = body.readNBytes(MAX_BYTES + 1);
            if (bytes.length > MAX_BYTES) {
                throw new java.io.UncheckedIOException(new IOException("peer list too large"));
            }
            return parse(new String(bytes, StandardCharsets.UTF_8));
        } catch (IOException e) {
            throw new java.io.UncheckedIOException(e);
        }
    }
}

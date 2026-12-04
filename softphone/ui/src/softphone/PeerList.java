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
        String scheme = url.getScheme();
        if (!"http".equals(scheme) && !"https".equals(scheme)) {
            throw new IOException("peer list URL must be http or https");
        }
        try (HttpClient client = HttpClient.newBuilder().connectTimeout(timeout).build()) {
            Future<List<Peer>> result = client
                    .sendAsync(HttpRequest.newBuilder(url).build(), HttpResponse.BodyHandlers.ofInputStream())
                    .thenApplyAsync(PeerList::read);
            try {
                return result.get(timeout.toMillis(), TimeUnit.MILLISECONDS);
            } catch (TimeoutException e) {
                throw new IOException("peer list query timed out", e);
            } catch (ExecutionException e) {
                throw new IOException("peer list query failed: " + e.getCause().getMessage(), e);
            } finally {
                result.cancel(true);
                client.shutdownNow();  // close() would otherwise wait for a stalled reply
            }
        }
    }

    private static List<Peer> read(HttpResponse<java.io.InputStream> response) {
        try (var body = response.body()) {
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

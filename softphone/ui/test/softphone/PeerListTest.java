package softphone;

import com.sun.net.httpserver.HttpServer;

import java.io.IOException;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.URI;
import java.nio.charset.StandardCharsets;
import java.time.Duration;
import java.util.List;

public final class PeerListTest {
    private static int failures = 0;

    private static void check(boolean ok, String what) {
        if (!ok) {
            System.out.println("FAIL " + what);
            failures++;
        }
    }

    private static void parses(String text, Peer... want) {
        List<Peer> got = PeerList.parse(text);
        check(got.equals(List.of(want)), "parse [" + text + "]: got " + got);
    }

    private static final Peer ALICE = new Peer("sip:alice@h:5080", "Alice");
    private static final Peer BOB = new Peer("sip:bob@h", "Bob the Builder");

    private static void parsing() {
        parses("sip:alice@h:5080 Alice\nsip:bob@h Bob the Builder\n", ALICE, BOB);
        parses("sip:alice@h:5080 Alice\r\nsip:bob@h Bob the Builder", ALICE, BOB);
        parses("﻿sip:alice@h:5080 Alice", ALICE);
        parses("sip:alice@h:5080   Alice  ", ALICE);
        parses("");
        // bad lines are left out, good ones kept
        parses("\n# comment\nbob Bob\nsip: x\nsips:a@h A\nsip:nameless\nsip:blank   \n"
                + " sip:lead@h Lead\nsip:t\ta@h Tab\nsip:alice@h:5080 Alice\n<html>", ALICE);
        parses("sip:alice@h:5080 Al\u0007ice");
        parses("sip:x@h Zoë 中", new Peer("sip:x@h", "Zoë 中"));
        // the same address once only: the first wins
        parses("sip:alice@h:5080 Alice\nsip:alice@h:5080 Other", ALICE);
        // a wheel cannot hold an unlimited list
        StringBuilder many = new StringBuilder();
        for (int i = 0; i < PeerList.MAX_PEERS + 20; i++) {
            many.append("sip:u").append(i).append("@h U\n");
        }
        check(PeerList.parse(many.toString()).size() == PeerList.MAX_PEERS, "peer limit");
    }

    private static boolean fails(URI url) throws InterruptedException {
        try {
            PeerList.fetch(url, Duration.ofMillis(800));
            return false;
        } catch (IOException e) {
            return true;
        }
    }

    private static void fetching() throws Exception {
        HttpServer server = HttpServer.create(new InetSocketAddress(InetAddress.getLoopbackAddress(), 0), 0);
        serve(server, "/peers", 200, "sip:alice@h:5080 Alice\n".getBytes(StandardCharsets.UTF_8));
        serve(server, "/missing", 404, "sip:alice@h:5080 Alice\n".getBytes(StandardCharsets.UTF_8));
        serve(server, "/huge", 200, new byte[PeerList.MAX_BYTES + 1]);
        server.createContext("/slow", exchange -> {
            try {
                Thread.sleep(3000);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
            exchange.close();
        });
        server.createContext("/stall", exchange -> {  // headers, then nothing
            exchange.sendResponseHeaders(200, 0);
            exchange.getResponseBody().write('s');
            exchange.getResponseBody().flush();
            try {
                Thread.sleep(3000);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
            exchange.close();
        });
        server.setExecutor(java.util.concurrent.Executors.newVirtualThreadPerTaskExecutor());
        server.start();
        String base = "http://127.0.0.1:" + server.getAddress().getPort();
        try {
            check(PeerList.fetch(URI.create(base + "/peers"), Duration.ofSeconds(5)).equals(List.of(ALICE)), "fetch");
            check(fails(URI.create(base + "/missing")), "404 is an error");
            check(fails(URI.create(base + "/huge")), "oversize is an error");
            for (String path : new String[] {"/slow", "/stall"}) {
                long start = System.nanoTime();
                check(fails(URI.create(base + path)), path + " is an error");
                check(System.nanoTime() - start < Duration.ofMillis(2500).toNanos(), path + " respects the timeout");
            }
            check(fails(URI.create("file:///etc/passwd")), "only http");
            check(fails(URI.create("peers.txt")), "relative");
        } finally {
            server.stop(0);
        }
        check(fails(URI.create(base + "/peers")), "server gone");
    }

    private static void login() throws Exception {
        HttpServer server = HttpServer.create(new InetSocketAddress(InetAddress.getLoopbackAddress(), 0), 0);
        String[] sent = {null};
        server.createContext("/peers", exchange -> {
            sent[0] = exchange.getRequestHeaders().getFirst("Authorization");
            boolean ok = "Basic dXNlcjpww6RzczpyZA==".equals(sent[0]);  // user, p\u00e4ss:rd
            byte[] body = "sip:alice@h:5080 Alice\n".getBytes(StandardCharsets.UTF_8);
            exchange.sendResponseHeaders(ok ? 200 : 401, body.length);
            try (var out = exchange.getResponseBody()) {
                out.write(body);
            }
        });
        server.start();
        URI url = URI.create("http://127.0.0.1:" + server.getAddress().getPort() + "/peers");
        Duration t = Duration.ofSeconds(5);
        try {
            var good = new PeerList.Login("user", "p\u00e4ss:rd");
            check(PeerList.fetch(url, t, good).equals(List.of(ALICE)), "login accepted");
            for (PeerList.Login bad : new PeerList.Login[] {null, new PeerList.Login("user", "no")}) {
                try {
                    PeerList.fetch(url, t, bad);
                    check(false, "bad login must fail");
                } catch (PeerList.RefusedException e) {
                    check(!e.getMessage().contains("no"), "no password in the message");
                }
            }
            check(!good.toString().contains("rd"), "no password in toString: " + good);
        } finally {
            server.stop(0);
        }
        // a password is never sent unencrypted to another machine
        try {
            PeerList.fetch(URI.create("http://192.0.2.1/peers"), Duration.ofMillis(500),
                    new PeerList.Login("user", "secret"));
            check(false, "plain http with a login");
        } catch (IOException e) {
            check(e.getMessage().contains("https"), "says why: " + e.getMessage());
        }
    }

    private static void hiding() {
        List<Peer> all = List.of(ALICE, BOB, new Peer("sip:alice@other", "Other Alice"));
        for (String me : new String[] {"sip:alice@h", "sip:alice@h:5090", "sip:alice@H;transport=udp"}) {
            check(PeerList.without(all, me).equals(all.subList(1, 3)), "hide " + me);
        }
        check(PeerList.without(all, "sip:Alice@h").equals(all), "user names are case-sensitive");
        check(PeerList.without(all, null).equals(all), "nothing to hide");
        check(PeerList.without(all, "").equals(all), "nothing to hide");
    }

    private static void serve(HttpServer server, String path, int status, byte[] body) {
        server.createContext(path, exchange -> {
            exchange.sendResponseHeaders(status, body.length);
            try (var out = exchange.getResponseBody()) {
                out.write(body);
            } catch (IOException e) {
                // the reader gave up, as it should for the oversize body
            }
        });
    }

    public static void main(String[] args) throws Exception {
        parsing();
        fetching();
        login();
        hiding();
        if (failures > 0) System.exit(1);
        System.out.println("PeerList: all tests passed");
        System.exit(0);  // do not wait for the slow handlers
    }
}

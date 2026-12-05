// A headless stand-in for the app: runs the SIP client in control mode and
// drives enrolment with the real classes. Used by enrol-chain.sh.
//   java softphone.EnrolDriver <server-url> <serial> <code or -> <client command...>
// Exits 0 once the device is enrolled and registered.
package softphone;

import java.net.URI;
import java.time.Duration;
import java.util.Arrays;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;

public final class EnrolDriver {
    public static void main(String[] args) throws Exception {
        Process client = new ProcessBuilder(Arrays.copyOfRange(args, 3, args.length))
                .redirectError(ProcessBuilder.Redirect.INHERIT).start();
        CountDownLatch enrolled = new CountDownLatch(1);
        CountDownLatch registered = new CountDownLatch(1);
        AtomicBoolean typed = new AtomicBoolean();
        EnrolRunner[] runner = new EnrolRunner[1];
        ClientLink link = new ClientLink(client.getInputStream(), client.getOutputStream(),
                new ClientLink.Listener() {
                    @Override
                    public void onEvent(Event event) {
                        System.out.println("event " + event);
                        if (event.type() == Event.Type.REGISTERED) {
                            registered.countDown();
                        }
                        runner[0].event(event);
                    }

                    @Override
                    public void onClosed() {
                        System.out.println("client closed");
                    }
                });
        runner[0] = new EnrolRunner(new Enrolment(URI.create(args[0]), Duration.ofSeconds(10)),
                args[1], link::send, flow -> {
                    System.out.println("status " + flow.status() + " " + flow.message());
                    if (flow.status() == EnrolFlow.Status.NEED_CODE && !args[2].equals("-")
                            && !typed.getAndSet(true)) {
                        runner[0].code(args[2]);
                    }
                    if (flow.status() == EnrolFlow.Status.ENROLLED) {
                        System.out.println("enrolled as " + flow.name());
                        enrolled.countDown();
                    }
                });
        link.start();
        boolean ok = enrolled.await(40, TimeUnit.SECONDS) && registered.await(20, TimeUnit.SECONDS);
        Thread.sleep(1000);  // let CONFIRMED be written
        link.send("QUIT");
        client.waitFor(10, TimeUnit.SECONDS);
        client.destroyForcibly();
        runner[0].close();
        System.exit(ok ? 0 : 1);
    }
}

package softphone;

import java.time.Duration;
import java.util.List;
import java.util.concurrent.Executors;
import java.util.concurrent.RejectedExecutionException;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;
import java.util.function.Consumer;
import java.util.function.Predicate;

/**
 * Carries out EnrolFlow's steps on its own thread. The methods may be called
 * from any thread; changes are reported on the runner's thread.
 */
public final class EnrolRunner implements AutoCloseable {
    private final EnrolFlow flow = new EnrolFlow();
    private final Enrolment server;
    private final String serial;
    private final Predicate<String> send;
    private final Consumer<EnrolFlow> changed;
    private final ScheduledExecutorService thread = Executors.newSingleThreadScheduledExecutor(r -> {
        Thread t = new Thread(r, "enrolment");
        t.setDaemon(true);
        return t;
    });

    /** @param send writes a line to the SIP client */
    public EnrolRunner(Enrolment server, String serial, Predicate<String> send, Consumer<EnrolFlow> changed) {
        this.server = server;
        this.serial = serial;
        this.send = send;
        this.changed = changed;
    }

    public void event(Event event) {
        later(Duration.ZERO, () -> run(flow.event(event)));
    }

    public void code(String entered) {
        later(Duration.ZERO, () -> run(flow.code(entered)));
    }

    @Override
    public void close() {
        thread.shutdownNow();
    }

    private void run(List<EnrolFlow.Step> steps) {
        changed.accept(flow);
        for (EnrolFlow.Step step : steps) {
            later(step.delay(), () -> perform(step));
        }
    }

    private void perform(EnrolFlow.Step step) {
        try {
            if (step instanceof EnrolFlow.Enrol enrol) {
                run(flow.enrolResult(server.enrol(serial, enrol.code())));
            } else if (step instanceof EnrolFlow.Confirm confirm) {
                run(flow.confirmResult(server.confirm(serial, confirm.sipPassword())));
            } else if (step instanceof EnrolFlow.Send line) {
                send.test(line.line());
                flow.sent(line.line());
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();  // closing
        }
    }

    private void later(Duration delay, Runnable task) {
        try {
            thread.schedule(task, delay.toMillis(), TimeUnit.MILLISECONDS);
        } catch (RejectedExecutionException e) {
            // closed: nothing more to do
        }
    }
}

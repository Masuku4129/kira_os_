package org.kiraos.terminal;

import java.io.ByteArrayOutputStream;
import java.io.PipedInputStream;
import java.io.PipedOutputStream;
import java.io.OutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.TimeUnit;
import java.util.function.BooleanSupplier;

final class GuestTerminalSessionTest {
    private static void waitFor(BooleanSupplier condition) throws Exception {
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(4);
        while (!condition.getAsBoolean()) {
            if (System.nanoTime() >= deadline) throw new AssertionError("Session timed out");
            Thread.sleep(10);
        }
    }

    public static void main(String[] args) throws Exception {
        PipedInputStream serial = new PipedInputStream();
        PipedOutputStream guestOutput = new PipedOutputStream(serial);
        ByteArrayOutputStream guestInput = new ByteArrayOutputStream();
        GuestTerminalSession session = new GuestTerminalSession(() -> new GuestTerminalSession.Transport() {
            @Override public InputStream stdout() { return serial; }
            @Override public OutputStream stdin() { return guestInput; }
            @Override public Integer exitCode() { return 7; }
            @Override public void close() throws java.io.IOException { serial.close(); }
        });
        try {
            waitFor(() -> session.status().equals("Local KIRA console"));
            guestOutput.write("Кира> ".getBytes(StandardCharsets.UTF_8));
            waitFor(() -> session.snapshot().equals("Кира> "));
            if (!session.submit("help")) throw new AssertionError();
            waitFor(() -> guestInput.toString(StandardCharsets.UTF_8).equals("help\r"));
            guestOutput.close();
            waitFor(() -> session.status().equals("Guest exited (7)"));
            // Status is published before final close; no further writes are required.
        } finally {
            guestOutput.close();
            session.close();
        }
        if (session.submit("extra")) throw new AssertionError("Closed session accepted a line");
        System.out.println("local asynchronous terminal lifecycle passed");
    }
}

package org.kiraos.terminal;

import java.nio.charset.StandardCharsets;

final class SerialTranscriptTest {
    private static void check(boolean ok) {
        if (!ok) throw new AssertionError();
    }

    private static void rejects(String line) {
        try {
            SerialTranscript.encodeLine(line);
            throw new AssertionError("Accepted invalid line");
        } catch (IllegalArgumentException expected) {
            // Expected.
        }
    }

    public static void main(String[] args) {
        SerialTranscript serial = new SerialTranscript();
        char[] part = "Кира> 😀\bготово\r\n".toCharArray();
        serial.append(part, part.length);
        check(serial.snapshot().equals("Кира> готово\n"));
        char[] many = ("😀".repeat(30000) + "OK").toCharArray();
        serial.append(many, many.length);
        String snapshot = serial.snapshot();
        check(snapshot.length() <= SerialTranscript.CAPACITY);
        check(snapshot.endsWith("OK") && snapshot.codePointAt(0) == 0x1f600);
        check(new String(SerialTranscript.encodeLine("помощь"), StandardCharsets.UTF_8).equals("помощь\r"));
        check(SerialTranscript.encodeLine("x".repeat(512)).length == 513);
        rejects("xy\nxy");
        rejects("x".repeat(513));
        rejects("я".repeat(257));
        rejects("\ud800");
        System.out.println("local serial transcript and bounded line checks passed");
    }
}

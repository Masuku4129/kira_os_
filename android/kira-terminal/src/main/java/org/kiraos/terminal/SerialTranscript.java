package org.kiraos.terminal;

import java.nio.charset.StandardCharsets;

/** Bounded plain-text view of one local guest serial stream (not a VT emulator). */
final class SerialTranscript {
    static final int CAPACITY = 32768;
    static final int MAX_LINE_BYTES = 512;
    private final StringBuilder text = new StringBuilder(CAPACITY);

    synchronized void append(char[] chunk, int count) {
        if (count < 0 || count > chunk.length) throw new IllegalArgumentException("Invalid count");
        for (int i = 0; i < count; i++) {
            char ch = chunk[i];
            if (ch == '\b') {
                int end = text.length();
                if (end > 0 && text.charAt(end - 1) != '\n') {
                    int start = end - Character.charCount(text.codePointBefore(end));
                    text.delete(start, end);
                }
            } else if (ch == '\n' || ch == '\t' || !Character.isISOControl(ch)) {
                if (text.length() == CAPACITY) {
                    // Evict a block, not one character per incoming character.
                    int start = CAPACITY / 8;
                    if (Character.isLowSurrogate(text.charAt(start))) start++;
                    text.delete(0, start);
                }
                text.append(ch);
            }
        }
    }

    synchronized String snapshot() {
        return text.toString();
    }

    /** Encode one line explicitly submitted by the local app user. */
    static byte[] encodeLine(String line) {
        if (line.length() > MAX_LINE_BYTES) throw new IllegalArgumentException("Line too long");
        for (int i = 0; i < line.length(); i++) {
            char ch = line.charAt(i);
            if (Character.isISOControl(ch)) throw new IllegalArgumentException("Unexpected control");
            if (Character.isHighSurrogate(ch)) {
                if (++i >= line.length() || !Character.isLowSurrogate(line.charAt(i)))
                    throw new IllegalArgumentException("Invalid UTF-16");
            } else if (Character.isLowSurrogate(ch)) {
                throw new IllegalArgumentException("Invalid UTF-16");
            }
        }
        byte[] bytes = (line + "\r").getBytes(StandardCharsets.UTF_8);
        if (bytes.length > MAX_LINE_BYTES + 1) throw new IllegalArgumentException("Line too long");
        return bytes;
    }
}

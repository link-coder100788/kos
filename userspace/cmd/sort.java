// sort [-r] [-n] [-u] [-f] [file]...: the lines of the files (or stdin),
// sorted. -r reverses the order, -n compares numbers (a line that doesn't
// start with one counts as 0), -u leaves out repeated lines, -f ignores
// case. Written in Java: make disk builds it into /bin/sort.jar, which KOS
// runs on its JVM (make openjdk).
import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;

public class sort {
    static double number(String line) {
        int end = 0;
        String s = line.strip();
        while (end < s.length() && (Character.isDigit(s.charAt(end)) || "+-.eE".indexOf(s.charAt(end)) >= 0)) end++;
        try {
            return Double.parseDouble(s.substring(0, end));
        } catch (NumberFormatException e) {
            return 0;
        }
    }

    public static void main(String[] args) throws IOException {
        boolean reverse = false, numeric = false, unique = false, fold = false;
        List<String> files = new ArrayList<>();
        for (String a : args) {
            if (a.startsWith("-") && a.length() > 1) {
                for (char c : a.substring(1).toCharArray()) {
                    switch (c) {
                        case 'r' -> reverse = true;
                        case 'n' -> numeric = true;
                        case 'u' -> unique = true;
                        case 'f' -> fold = true;
                        default -> {
                            System.err.println("sort: unknown option -" + c);
                            System.err.println("usage: sort [-r] [-n] [-u] [-f] [file]...");
                            System.exit(2);
                        }
                    }
                }
            } else {
                files.add(a);
            }
        }
        List<String> lines = new ArrayList<>();
        int status = 0;
        if (files.isEmpty()) {
            BufferedReader in = new BufferedReader(new InputStreamReader(System.in, StandardCharsets.UTF_8));
            for (String line; (line = in.readLine()) != null; ) lines.add(line);
        }
        for (String f : files) {
            try {
                lines.addAll(Files.readAllLines(Path.of(f), StandardCharsets.UTF_8));
            } catch (IOException e) {
                System.err.println("sort: " + f + ": no such file");
                status = 1;
            }
        }
        Comparator<String> order = fold ? String.CASE_INSENSITIVE_ORDER : Comparator.naturalOrder();
        if (numeric) order = Comparator.comparingDouble(sort::number).thenComparing(order);
        if (reverse) order = order.reversed();
        lines.sort(order);
        StringBuilder out = new StringBuilder();
        String last = null;
        for (String line : lines) {
            if (unique && last != null && order.compare(last, line) == 0) continue;
            out.append(line).append('\n');
            last = line;
        }
        System.out.print(out);
        System.out.flush();
        System.exit(status);
    }
}

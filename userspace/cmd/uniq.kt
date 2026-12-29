// uniq [-c] [-d] [-u] [-i] [file]: the lines of the file (or stdin), with
// each run of the same line written once. -c puts how many times it came
// before it, -d writes only lines that repeat, -u only lines that don't,
// -i ignores case. Like Unix's, it only merges neighbours: `sort | uniq`
// for the whole file. Written in Kotlin: make disk builds it into
// /bin/uniq.jar, which KOS runs on its JVM with Kotlin's runtime from
// /.kos/lib/kotlin (make openjdk).
import java.io.File
import kotlin.system.exitProcess

fun main(args: Array<String>) {
    var count = false
    var onlyRepeated = false
    var onlyUnique = false
    var ignoreCase = false
    val files = mutableListOf<String>()
    for (a in args) {
        if (a.startsWith("-") && a.length > 1) {
            for (c in a.drop(1)) {
                when (c) {
                    'c' -> count = true
                    'd' -> onlyRepeated = true
                    'u' -> onlyUnique = true
                    'i' -> ignoreCase = true
                    else -> {
                        System.err.println("uniq: unknown option -$c")
                        System.err.println("usage: uniq [-c] [-d] [-u] [-i] [file]")
                        exitProcess(2)
                    }
                }
            }
        } else {
            files += a
        }
    }
    if (files.size > 1) {
        System.err.println("uniq: one file at most")
        exitProcess(2)
    }
    val lines = try {
        if (files.isEmpty()) generateSequence(::readLine).toList() else File(files[0]).readLines()
    } catch (e: java.io.IOException) {
        System.err.println("uniq: ${files[0]}: no such file")
        exitProcess(1)
    }

    // Runs of equal lines, as (the first of them, how many).
    val runs = mutableListOf<Pair<String, Int>>()
    for (line in lines) {
        val last = runs.lastOrNull()
        if (last != null && last.first.equals(line, ignoreCase)) runs[runs.size - 1] = last.first to last.second + 1
        else runs += line to 1
    }
    val out = StringBuilder()
    for ((line, n) in runs) {
        if (onlyRepeated && n < 2) continue
        if (onlyUnique && n > 1) continue
        if (count) out.append("%7d ".format(n))
        out.append(line).append('\n')
    }
    print(out)
    System.out.flush()
}

// The output of validation steps: read from the pipes, written to the logs and shown on the terminal, each on threads
// that never wait for PowerShell or for the terminal. Compiled in memory by _validation.ps1 (C# 5: Windows PowerShell
// 5.1 can load it too).
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;

// A log that several threads write whole lines to. It never throws: a write that fails is kept in Failure.
public sealed class Ssf2tLogFile : IDisposable
{
    const int FlushMilliseconds = 1000;
    readonly object gate = new object();
    readonly Timer timer;
    StreamWriter writer;
    bool dirty;
    string failure;

    public Ssf2tLogFile(string path) : this(new FileStream(path, FileMode.Append, FileAccess.Write, FileShare.ReadWrite, 65536)) { }

    public Ssf2tLogFile(Stream stream)
    {
        writer = new StreamWriter(stream, new UTF8Encoding(false), 16384);
        timer = new Timer(delegate { Flush(); }, null, FlushMilliseconds, FlushMilliseconds);
    }

    public string Failure { get { lock (gate) return failure; } }

    public void WriteLine(string line) { Write(line + Environment.NewLine); }

    public void Write(string text)
    {
        lock (gate)
        {
            if (writer == null || failure != null) return;
            dirty = true;
            try { writer.Write(text); } catch (Exception error) { failure = error.Message; }
        }
    }

    public void Flush()
    {
        lock (gate)
        {
            if (writer == null || failure != null || !dirty) return;
            dirty = false;
            try { writer.Flush(); } catch (Exception error) { failure = error.Message; }
        }
    }

    public void Dispose()
    {
        timer.Dispose();
        Flush();
        lock (gate)
        {
            if (writer == null) return;
            try { writer.Dispose(); } catch (Exception error) { if (failure == null) failure = error.Message; }
            writer = null;
        }
    }
}

// What goes to the terminal, in order, from a thread of its own: a terminal that is slow or stopped holds nothing up.
public sealed class Ssf2tScreen
{
    const long EchoLimit = 4 << 20;
    readonly object gate = new object();
    readonly Queue<string> waiting = new Queue<string>();
    long size;
    long leftOut;
    bool busy;

    public bool Idle { get { lock (gate) return !busy; } }

    public void Write(string text)
    {
        lock (gate) Add(text);
    }

    public void WriteLine(string line) { Write(line + Environment.NewLine); }

    // Output of the steps: while the terminal is this far behind it is counted and left to the logs.
    public void Echo(string line)
    {
        lock (gate)
        {
            if (size > EchoLimit) { leftOut++; return; }
            Add(line + Environment.NewLine);
        }
    }

    public bool WaitIdle(int milliseconds)
    {
        DateTime end = DateTime.UtcNow.AddMilliseconds(milliseconds);
        lock (gate)
        {
            while (busy)
            {
                double left = (end - DateTime.UtcNow).TotalMilliseconds;
                if (milliseconds >= 0 && left <= 0) return false;
                Monitor.Wait(gate, milliseconds < 0 ? Timeout.Infinite : Math.Max(1, (int)left));
            }
            return true;
        }
    }

    void Add(string text)
    {
        if (leftOut > 0)
        {
            string note = "(" + leftOut + " lines were too many for this terminal; the logs have them)" + Environment.NewLine;
            leftOut = 0;
            waiting.Enqueue(note);
            size += note.Length;
        }
        waiting.Enqueue(text);
        size += text.Length;
        if (busy) return;
        busy = true;
        ThreadPool.QueueUserWorkItem(delegate { Drain(); });
    }

    void Drain()
    {
        while (true)
        {
            string text;
            lock (gate)
            {
                if (waiting.Count == 0 && leftOut > 0) Add("");
                if (waiting.Count == 0)
                {
                    busy = false;
                    Monitor.PulseAll(gate);
                    return;
                }
                text = waiting.Dequeue();
                size -= text.Length;
            }
            // A terminal that is gone must not end the run.
            try { Console.Out.Write(text); } catch (Exception) { }
        }
    }
}

// Reads stdout and stderr of one step at the same time, a thread for each, and writes every line to the log of the step
// and to the log of the run. A log that is slow to write slows the step down; nothing is dropped and little is held.
public sealed class Ssf2tStepOutput
{
    const int BlockBytes = 65536;
    const int LineBytes = 1 << 20;
    const long QueueLimit = 4 << 20;
    static readonly UTF8Encoding Loose = new UTF8Encoding(false);
    static readonly UTF8Encoding Strict = new UTF8Encoding(false, true);

    readonly object gate = new object();
    readonly Ssf2tLogFile stepLog;
    readonly Ssf2tLogFile runLog;
    readonly string prefix;
    readonly Ssf2tScreen echo;
    readonly EventWaitHandle activity;
    readonly Queue<string> lines;
    readonly List<Reader> readers = new List<Reader>();
    long queued;
    volatile bool closed;
    volatile string failure;
    long bytesRead;
    long reads;

    // Lines wait in TakeLines when the runner has to act on them; echo shows them on the terminal as well.
    public Ssf2tStepOutput(Ssf2tLogFile stepLog, Ssf2tLogFile runLog, string id, bool keepLines, Ssf2tScreen echo, EventWaitHandle activity)
    {
        this.stepLog = stepLog;
        this.runLog = runLog;
        this.echo = echo;
        this.activity = activity;
        prefix = "[" + id + "] ";
        if (keepLines) lines = new Queue<string>();
    }

    public string Failure { get { lock (gate) return failure ?? stepLog.Failure ?? runLog.Failure; } }
    public long BytesRead { get { return Interlocked.Read(ref bytesRead); } }
    public long Reads { get { return Interlocked.Read(ref reads); } }

    public bool Ended
    {
        get { foreach (Reader reader in readers) if (!reader.Ended) return false; return true; }
    }

    // Every reader waits for more: what a process wrote before it ended has been read.
    public bool Waiting
    {
        get { foreach (Reader reader in readers) if (!reader.Ended && !reader.Waiting) return false; return true; }
    }

    public void Start(Stream output, Stream error)
    {
        readers.Add(new Reader(this, output, false));
        readers.Add(new Reader(this, error, true));
        foreach (Reader reader in readers) reader.Start();
    }

    // A whole captured stream. True when some of it was not text.
    public bool Import(string path, bool isError)
    {
        Channel channel = new Channel(this, isError, false);
        byte[] block = new byte[BlockBytes];
        using (FileStream file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite, 1))
        {
            for (int count = file.Read(block, 0, block.Length); count > 0; count = file.Read(block, 0, block.Length)) channel.Take(block, count);
        }
        channel.End();
        return channel.Binary;
    }

    public string[] TakeLines()
    {
        if (lines == null) return new string[0];
        lock (lines)
        {
            string[] taken = lines.ToArray();
            lines.Clear();
            queued = 0;
            Monitor.PulseAll(lines);
            return taken;
        }
    }

    // Ends the reading although a pipe is still open. Nothing reaches the logs after this returns.
    public void Close()
    {
        lock (gate) closed = true;
        if (lines != null) lock (lines) Monitor.PulseAll(lines);
        foreach (Reader reader in readers) reader.Stop();
    }

    // Terminal colors go and any other control character stays visible as \xNN.
    public static string Clean(string line)
    {
        int first = 0;
        while (first < line.Length && !IsControl(line[first])) first++;
        if (first == line.Length) return line;
        StringBuilder text = new StringBuilder(line, 0, first, line.Length + 16);
        for (int index = first; index < line.Length; index++)
        {
            char value = line[index];
            if (!IsControl(value)) { text.Append(value); continue; }
            int end = value == '\x1B' ? SequenceEnd(line, index) : 0;
            if (end > 0) index = end;
            else text.Append("\\x").Append(((int)value).ToString("X2"));
        }
        return text.ToString();
    }

    static bool IsControl(char value) { return value < ' ' && value != '\t' && value != '\n' || value == '\x7F'; }

    static int SequenceEnd(string line, int start)
    {
        if (start + 1 >= line.Length || line[start + 1] != '[') return 0;
        for (int index = start + 2; index < line.Length; index++)
        {
            char value = line[index];
            if (value >= 'A' && value <= 'Z' || value >= 'a' && value <= 'z') return index;
            if (!(value >= '0' && value <= '9' || value == ';' || value == '?')) return 0;
        }
        return 0;
    }

    void Fail(string message)
    {
        lock (gate) if (failure == null && !closed) failure = message;
    }

    void Keep(string line)
    {
        lock (lines)
        {
            while (queued > QueueLimit && !closed) Monitor.Wait(lines);
            lines.Enqueue(line);
            queued += line.Length + 1;
        }
        activity.Set();
    }

    void Commit(StringBuilder step, StringBuilder run)
    {
        if (step.Length == 0) return;
        lock (gate)
        {
            if (!closed)
            {
                stepLog.Write(step.ToString());
                runLog.Write(run.ToString());
            }
        }
        step.Clear();
        run.Clear();
    }

    sealed class Reader
    {
        [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
        [DllImport("kernel32.dll")] static extern IntPtr OpenThread(uint access, bool inherit, uint id);
        [DllImport("kernel32.dll")] static extern bool CancelSynchronousIo(IntPtr thread);
        [DllImport("kernel32.dll")] static extern bool CancelIoEx(SafeHandle file, IntPtr overlapped);
        [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);

        readonly Ssf2tStepOutput owner;
        readonly Stream stream;
        readonly Channel channel;
        readonly Thread thread;
        volatile uint id;
        volatile bool waiting;
        volatile bool ended;

        public Reader(Ssf2tStepOutput owner, Stream stream, bool isError)
        {
            this.owner = owner;
            this.stream = stream;
            channel = new Channel(owner, isError, true);
            thread = new Thread(Run, 262144) { IsBackground = true };
        }

        public bool Ended { get { return ended; } }
        public bool Waiting { get { return waiting; } }

        public void Start() { thread.Start(); }

        void Run()
        {
            id = GetCurrentThreadId();
            byte[] block = new byte[BlockBytes];
            try
            {
                for (int count = Next(block); count > 0; count = Next(block))
                {
                    Interlocked.Add(ref owner.bytesRead, count);
                    Interlocked.Increment(ref owner.reads);
                    // After a failure the pipe is still emptied: the step must be able to end.
                    try { if (owner.failure == null) channel.Take(block, count); } catch (Exception error) { owner.Fail(error.Message); }
                }
                channel.End();
            }
            catch (Exception error) { owner.Fail("the output could not be read: " + error.Message); }
            try { stream.Dispose(); } catch (IOException) { }
            ended = true;
            owner.activity.Set();
        }

        int Next(byte[] block)
        {
            waiting = true;
            try { return owner.closed ? 0 : stream.Read(block, 0, block.Length); }
            finally { waiting = false; }
        }

        // The pipe is synchronous in Windows PowerShell and overlapped in recent .NET: each has its own way to end a read.
        public void Stop()
        {
            FileStream pipe = stream as FileStream;
            for (int turn = 0; turn < 40 && !ended; turn++)
            {
                try { if (pipe != null) CancelIoEx(pipe.SafeFileHandle, IntPtr.Zero); } catch (ObjectDisposedException) { }
                IntPtr handle = OpenThread(1, false, id);
                if (handle != IntPtr.Zero)
                {
                    CancelSynchronousIo(handle);
                    CloseHandle(handle);
                }
                thread.Join(25);
            }
        }
    }

    // Cuts one stream into lines. Lines are found in the bytes, so no character and no color sequence is ever split.
    sealed class Channel
    {
        readonly Ssf2tStepOutput owner;
        readonly string mark;
        readonly bool returnEnds;
        readonly StringBuilder step = new StringBuilder();
        readonly StringBuilder run = new StringBuilder();
        byte[] held = new byte[4096];
        int heldBytes;
        bool afterReturn;
        bool started;
        bool inLine;

        public bool Binary;

        // A carriage return alone ends a line of a pipe (progress of a tool); in a captured file it stays visible.
        public Channel(Ssf2tStepOutput owner, bool isError, bool returnEnds)
        {
            this.owner = owner;
            this.returnEnds = returnEnds;
            mark = isError ? "[stderr] " : "";
        }

        public void Take(byte[] data, int count)
        {
            int start = 0;
            for (int index = 0; index < count; index++)
            {
                byte value = data[index];
                if (value == '\n')
                {
                    if (afterReturn) afterReturn = false;
                    else EndLine(data, start, index - start);
                    start = index + 1;
                }
                else if (value == '\r' && returnEnds)
                {
                    EndLine(data, start, index - start);
                    afterReturn = true;
                    start = index + 1;
                }
                else afterReturn = false;
            }
            Hold(data, start, count - start);
            while (heldBytes > LineBytes) WritePiece();
            owner.Commit(step, run);
        }

        public void End()
        {
            if (heldBytes > 0 || inLine) EndLine(held, 0, 0);
            owner.Commit(step, run);
        }

        void Hold(byte[] data, int start, int count)
        {
            if (count == 0) return;
            if (held.Length < heldBytes + count) Array.Resize(ref held, Math.Max(held.Length * 2, heldBytes + count));
            Buffer.BlockCopy(data, start, held, heldBytes, count);
            heldBytes += count;
        }

        void EndLine(byte[] data, int start, int count)
        {
            if (heldBytes > 0)
            {
                Hold(data, start, count);
                data = held;
                start = 0;
                count = heldBytes;
                heldBytes = 0;
            }
            if (!returnEnds && count > 0 && data[start + count - 1] == '\r') count--;
            WriteText(data, start, count);
            inLine = false;
        }

        // A line without an end must not be held whole: it goes on in the next log line.
        void WritePiece()
        {
            int cut = LineBytes;
            while (cut > LineBytes - 4 && (held[cut] & 0xC0) == 0x80) cut--;
            WriteText(held, 0, cut);
            inLine = true;
            heldBytes -= cut;
            Buffer.BlockCopy(held, cut, held, 0, heldBytes);
        }

        void WriteText(byte[] data, int start, int count)
        {
            string line = Loose.GetString(data, start, count);
            if (!started && line.Length > 0 && line[0] == '\uFEFF') line = line.Substring(1);
            started = true;
            if (line.IndexOf('\uFFFD') >= 0) line = Escape(data, start, count);
            string text = Clean(line);
            if (!Binary && text.Length != line.Length) Binary = HasBinary(line);
            if (inLine) text = "(same line) " + text;
            if (owner.lines != null) owner.Keep(text);
            step.Append(mark).Append(text).Append(Environment.NewLine);
            run.Append(owner.prefix).Append(mark).Append(text).Append(Environment.NewLine);
            if (owner.echo != null) owner.echo.Echo(mark + text);
        }

        string Escape(byte[] data, int start, int count)
        {
            try { return Strict.GetString(data, start, count); }
            catch (ArgumentException) { Binary = true; }
            StringBuilder text = new StringBuilder(count + 64);
            for (int index = start; index < start + count; index++)
            {
                if (data[index] < 0x80) text.Append((char)data[index]);
                else text.Append("\\x").Append(data[index].ToString("X2"));
            }
            return text.ToString();
        }

        static bool HasBinary(string line)
        {
            foreach (char value in line) if (value <= '\x08') return true;
            return false;
        }
    }
}

// Reads logs of any size without holding them.
public static class Ssf2tLogText
{
    const long KeptCharacters = 8 << 20;

    static StreamReader Open(string path)
    {
        return new StreamReader(new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite, 65536), new UTF8Encoding(false), true, 65536);
    }

    // The output part of a step log: after its head and before the result at its end.
    static IEnumerable<string> Lines(string path)
    {
        using (StreamReader reader = Open(path))
        {
            string line;
            while ((line = reader.ReadLine()) != null && line != "--- output ---") { }
            string rule = null;
            while ((line = reader.ReadLine()) != null)
            {
                if (rule != null)
                {
                    if (line.StartsWith("Status:    ", StringComparison.Ordinal)) yield break;
                    yield return rule;
                    rule = null;
                }
                if (line == "---") rule = line;
                else yield return line;
            }
            if (rule != null) yield return rule;
        }
    }

    // The whole output, or of a long one the crash report in it and its last lines.
    public static string[] Body(string path, int most)
    {
        List<string> report = new List<string>();
        Queue<string> tail = new Queue<string>();
        long size = 0;
        bool dropped = false;
        foreach (string line in Lines(path))
        {
            if (report.Count > 0 ? report.Count < 400 : line.Contains("crash report, ")) report.Add(line);
            tail.Enqueue(line);
            size += line.Length;
            while (tail.Count > most || size > KeptCharacters && tail.Count > 1)
            {
                size -= tail.Dequeue().Length;
                dropped = true;
            }
        }
        List<string> body = new List<string>();
        if (dropped) body.AddRange(report);
        body.AddRange(tail);
        return body.ToArray();
    }

    // The first lines that match, each once.
    public static string[] Find(string path, string pattern, int most)
    {
        Regex regex = new Regex(pattern, RegexOptions.CultureInvariant | RegexOptions.Compiled);
        List<string> found = new List<string>();
        foreach (string line in Lines(path))
        {
            if (!regex.IsMatch(line)) continue;
            string text = line.Trim();
            if (found.Contains(text)) continue;
            found.Add(text);
            if (found.Count == most) break;
        }
        return found.ToArray();
    }

    // Brings a copy of a growing file up to date. The result is the size of the copy, to pass to the next call.
    public static long Follow(string source, string target, long copied)
    {
        using (FileStream from = new FileStream(source, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
        using (FileStream to = new FileStream(target, FileMode.OpenOrCreate, FileAccess.Write, FileShare.ReadWrite))
        {
            // Another run writes the same copy: then it is made anew.
            if (copied == 0 || to.Length != copied) { to.SetLength(0); copied = 0; }
            from.Position = copied;
            to.Position = copied;
            from.CopyTo(to, 1 << 20);
            return to.Position;
        }
    }
}

// A process and all it starts, even what lost its parent. Steps may still leave a process behind when they end by themselves.
public sealed class Ssf2tProcessGroup : IDisposable
{
    const uint BreakawayOk = 0x800;

    [StructLayout(LayoutKind.Sequential)]
    struct Limits
    {
        public long ProcessTime, JobTime;
        public uint Flags;
        public UIntPtr MinimumSet, MaximumSet;
        public uint ActiveProcesses;
        public UIntPtr Affinity;
        public uint Priority, Scheduling;
        public ulong Read, Written, Other, ReadBytes, WrittenBytes, OtherBytes;
        public UIntPtr ProcessMemory, JobMemory, PeakProcess, PeakJob;
    }

    [DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr CreateJobObject(IntPtr attributes, string name);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool SetInformationJobObject(IntPtr job, int kind, ref Limits limits, int size);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
    [DllImport("kernel32.dll")] static extern bool TerminateJobObject(IntPtr job, uint code);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);

    IntPtr job;

    public Ssf2tProcessGroup(IntPtr process)
    {
        job = CreateJobObject(IntPtr.Zero, null);
        if (job == IntPtr.Zero) throw new Win32Exception();
        Limits limits = new Limits { Flags = BreakawayOk };
        SetInformationJobObject(job, 9, ref limits, Marshal.SizeOf(typeof(Limits)));
        // A process that has already ended cannot join, and needs no one to stop it.
        AssignProcessToJobObject(job, process);
    }

    public void Stop() { if (job != IntPtr.Zero) TerminateJobObject(job, 1); }

    public void Dispose()
    {
        if (job != IntPtr.Zero) CloseHandle(job);
        job = IntPtr.Zero;
    }
}

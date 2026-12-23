using System;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;

// Prints a line per check and returns 42 when they all pass. Other values say which check
// failed.
static class Program
{
    static int Main()
    {
        Console.WriteLine("Hello from C# on the Pico 2");

        int result = 0;
        
        result = Run("GC", CheckGarbageCollection);

        if (result == 0)
            result = Run("exceptions", CheckExceptions);

        if (result == 0)
            result = Run("null references", CheckNullReference);

        if (result == 0)
            result = Run("doubles", CheckDoubles);
      
        if (result == 0)
            result = Run("GPIO", CheckGpio);

        if (result == 0)
            result = Run("threads", CheckThreads);

        if (result == 0)
            result = Run("thread cleanup", CheckThreadCleanup);

        if (result == 0)
            result = Run("GC with a busy thread", () => CheckGcWithBusyThread(SpinWithoutCalls));

        if (result == 0)
            result = Run("GC with a thread making calls", () => CheckGcWithBusyThread(SpinWithCalls));

        if (result == 0)
            result = Run("GC from a higher priority thread", CheckGcFromHigherPriority);

        if (result == 0)
            result = Run("interface calls while switching threads", CheckInterfaceCallsWhileSwitching);

        if (result == 0)
            result = Run("delegate callbacks from C", CheckCallbacksFromC);

        if (result == 0)
            result = Run("thread pool", CheckThreadPool);

        if (result == 0)
            result = Run("timers", CheckTimers);

        if (result == 0)
            result = Run("async", CheckAsync);

        if (result == 0)
            result = Run("execution stack", CheckExecutionStack);

        if (result == 0)
            result = Run("thread priority", CheckThreadPriority);

        if (result == 0)
            result = Run("locks on both cores", CheckLocksOnBothCores);

        if (result == 0)
            result = Run("interlocked on both cores", CheckInterlockedOnBothCores);

        if (result == 0)
            result = Run("GC with both cores allocating", CheckGcWithBothCoresAllocating);

        if (result == 0)
            result = Run("unaligned access", CheckUnalignedAccess);

        if (result != 0)
            return result;

        EchoLine();
        return 42;
    }

    // Reads a line and prints it back. Input ends (ReadLine returns null) when no host has the
    // USB serial port open, so a run with nobody attached doesn't wait forever.
    // Typing "overflow" tests a stack overflow instead, and "throw" an unhandled exception. Both
    // end a .NET process, so they can't be checks: the run stops, and the crash log ends with
    // "stack overflow in task 'managed'" or the unhandled exception.
    private static void EchoLine()
    {
        Console.WriteLine("Type a line:");
        string? line = Console.ReadLine();
        Console.WriteLine(line is null ? "No input" : $"You typed: {line}");
        if (line == "overflow")
            RecurseForever(0);
        if (line == "throw")
            throw new InvalidOperationException("You typed throw");
    }

    // Not a tail call, since it adds to the result, so every call takes another frame.
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int RecurseForever(int depth) => RecurseForever(depth + 1) + 1;

    private static int Run(string name, Func<int> check)
    {
        int result = check();
        Console.WriteLine(result == 0 ? $"{name}: pass" : $"{name}: fail ({result})");
        return result;
    }

    private sealed class Node
    {
        public Node? Next;
        public int Value;
    }

    // Garbage goes through a static so the compiler can't stack-allocate it away.
    private static byte[]? s_garbage;

    // Builds a list while churning garbage, so gen0 fills up and the GC runs (and compacts)
    // several times with the list only reachable from this method's frame. The list takes
    // 24-48 KB (compaction can pad each node), which with startup's objects passes 40 KB, so
    // this also checks that the GC lets live objects fill most of the 128 KB small object
    // segment (see the LOH threshold in gc.cpp).
    private static int CheckGarbageCollection()
    {
        const int NodeCount = 2000;

        Node? head = null;
        for (int i = 0; i < NodeCount; i++)
        {
            head = new Node { Next = head, Value = i };
            s_garbage = new byte[256];
        }

        GC.Collect();

        int count = 0;
        long sum = 0;
        for (Node? node = head; node != null; node = node.Next)
        {
            count++;
            sum += node.Value;
        }

        if (count != NodeCount)
            return 1;
        if (sum != (long)NodeCount * (NodeCount - 1) / 2)
            return 2;
        if (GC.CollectionCount(0) < 2)
            return 3;
        return 0;
    }

    private static int s_finallyCount;

    private static int CheckExceptions()
    {
        // Thrown three frames down, through a finally in each frame, and caught by a filter.
        try
        {
            ThrowAtDepth(3);
            return 10;
        }
        catch (InvalidOperationException ex) when (ex.Message == "depth 0")
        {
        }

        if (s_finallyCount != 4)
            return 11;

        // Thrown by a runtime helper instead of a throw statement.
        try
        {
            Divide(1, 0);
            return 12;
        }
        catch (DivideByZeroException ex)
        {
            // What an unhandled exception prints. It needs the type's RuntimeType, which is made
            // at run time on CoreLib's frozen object heap unless ILC saw a typeof for it, and
            // the stack trace, with method names from ILC's stack trace metadata.
            string text = ex.ToString();
            if (!text.StartsWith("System.DivideByZeroException: ", StringComparison.Ordinal))
                return 13;
            if (!text.Contains("Program.Divide(", StringComparison.Ordinal))
                return 14;
            if (!text.Contains("Program.CheckExceptions(", StringComparison.Ordinal))
                return 15;
        }

        // ILC's ARM32 code divides through CoreLib helpers that throw these themselves; the
        // M33 doesn't trap on division at all (it gives 0 for a divide by zero).
        try
        {
            Divide(int.MinValue, -1);
            return 16;
        }
        catch (OverflowException)
        {
        }

        try
        {
            DivideLong(1, 0);
            return 17;
        }
        catch (DivideByZeroException)
        {
        }

        return 0;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void ThrowAtDepth(int depth)
    {
        try
        {
            if (depth == 0)
                throw new InvalidOperationException("depth 0");

            ThrowAtDepth(depth - 1);
        }
        finally
        {
            s_finallyCount++;
        }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int Divide(int dividend, int divisor) => dividend / divisor;

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static long DivideLong(long dividend, long divisor) => dividend / divisor;

    // ILC doesn't emit null checks for these; it counts on an access near address 0 faulting,
    // in the method itself or in a runtime helper: the dispatch stub for the interface call,
    // and the write barrier for the reference store.
    private static int CheckNullReference()
    {
        try
        {
            ReadValue(null);
            return 20;
        }
        catch (NullReferenceException)
        {
        }

        try
        {
            WriteValue(null, 1);
            return 21;
        }
        catch (NullReferenceException)
        {
        }

        try
        {
            // The first call sets up the call site's dispatch cache, so the second goes through
            // the stub that faults on a null this.
            AddWith(s_adders[0]);
            AddWith(null);
            return 22;
        }
        catch (NullReferenceException)
        {
        }

        try
        {
            // ILC hands the field's address to the runtime's write barrier to store a
            // reference, so this one faults in there.
            StoreNext(null, new Node());
            return 23;
        }
        catch (NullReferenceException)
        {
        }

        return 0;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int ReadValue(Node? node) => node!.Value;

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void WriteValue(Node? node, int value) => node!.Value = value;

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void StoreNext(Node? node, Node? next) => node!.Next = next;

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int AddWith(IAdder? adder) => adder!.Add(1, 2);

    // Hands back its argument through a call ILC won't inline, so it can't fold the math at
    // compile time. (It does fold statics that are never written.)
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static T Opaque<T>(T value) => value;

#if SUBNORMAL_DOUBLES
    private const long EpsilonTimesFourBits = 4;
#else
    // The SDK's default double routines flush subnormals to zero.
    private const long EpsilonTimesFourBits = 0;
#endif

    // The M33's FPU is single precision only, so the double precision VFP instructions ILC
    // emits are undefined there. Each check covers a group of them, plus the runtime helpers
    // and C library calls ILC uses for the rest.
    private static int CheckDoubles()
    {
        double three = Opaque(3.0);
        double four = Opaque(4.0);

        // vmul, vadd, vsqrt, vcmp
        if (Math.Sqrt(three * three + four * four) != 5.0)
            return 30;
        // vdiv, vsub, vneg, vabs
        if (four / three - 1.0 >= 0.34 || -three > -2.9 || Math.Abs(-four) != 4.0)
            return 31;
        // int <-> double; out of range saturates
        if (Opaque(-7) / 2.0 != -3.5 || (int)(four * 2.6) != 10 || (int)(four / 0.0) != int.MaxValue)
            return 32;
        // float <-> double
        if ((float)(three / four) != 0.75f || Opaque(0.5f) + three != 3.5)
            return 33;
        // long <-> double, through runtime helpers
        long twoToThe40 = Opaque(1L << 40);
        if ((double)twoToThe40 != 1099511627776.0 || (long)(three * twoToThe40) != 3L << 40)
            return 34;
        // NaN compares unordered
        if (!double.IsNaN(three * 0.0 / (four - four)))
            return 35;
        // C library math
        if (Math.Abs(Math.Sin(three) - 0.1411200080598672) > 1e-12)
            return 36;
        // Formatting and parsing
        if (Math.Sqrt(three - 1.0).ToString() != "1.4142135623730951" || double.Parse("2.5") * four != 10.0)
            return 37;
        // Subnormals behave the way the build picked (PICO_DEFAULT_DOUBLE_IMPL in CMakeLists.txt)
        if (BitConverter.DoubleToInt64Bits(Opaque(double.Epsilon) * four) != EpsilonTimesFourBits)
            return 38;
        return 0;
    }

    // Blinks the board's LED, reading the pin back after each change. gpio_init leaves the
    // pin's input on, so gpio_get sees what gpio_put drives.
    private static int CheckGpio()
    {
        const int Blinks = 3;
        const int HalfPeriodMilliseconds = 200;

        uint led = Gpio.LedPin();
        Gpio.Init(led);
        Gpio.SetDir(led, 1);

        long start = Environment.TickCount64;
        for (int i = 0; i < Blinks; i++)
        {
            Gpio.Put(led, 1);
            if (Gpio.Get(led) != 1)
                return 40;
            Thread.Sleep(HalfPeriodMilliseconds);

            Gpio.Put(led, 0);
            if (Gpio.Get(led) != 0)
                return 40;
            Thread.Sleep(HalfPeriodMilliseconds);
        }

        if (Environment.TickCount64 - start < Blinks * 2 * HalfPeriodMilliseconds)
            return 41;
        return 0;
    }

    private static readonly object s_counterLock = new();
    private static int s_counter;

    // Two threads add to a counter under a lock, yielding while they hold it so the other one
    // has to wait for it, and each throws and catches an exception. Then Main joins them.
    private static int CheckThreads()
    {
        const int ThreadCount = 2;
        const int Increments = 100;

        int caught = 0;
        var threads = new Thread[ThreadCount];
        for (int t = 0; t < ThreadCount; t++)
        {
            threads[t] = new Thread(() =>
            {
                for (int i = 0; i < Increments; i++)
                {
                    lock (s_counterLock)
                    {
                        int value = s_counter;
                        Thread.Yield();
                        s_counter = value + 1;
                    }
                }

                try
                {
                    throw new InvalidOperationException();
                }
                catch (InvalidOperationException)
                {
                    Interlocked.Increment(ref caught);
                }
            });
            threads[t].Start();
        }

        foreach (Thread thread in threads)
        {
            if (!thread.Join(5000))
                return 50;
        }

        if (s_counter != ThreadCount * Increments)
            return 51;
        if (caught != ThreadCount)
            return 52;
        return 0;
    }

    // Starts and joins threads one after another, more of them than the heap has room for at
    // once, so Start runs out of memory if an ended thread's task (and its 8 KB stack) isn't
    // freed.
    private static int CheckThreadCleanup()
    {
        for (int i = 0; i < 20; i++)
        {
            var thread = new Thread(() => s_garbage = new byte[256]);
            try
            {
                thread.Start();
            }
            catch (OutOfMemoryException)
            {
                return 53;
            }

            if (!thread.Join(5000))
                return 54;
        }

        return 0;
    }

    private static volatile bool s_stopSpinning;
    private static int s_spinResult;

    // A GC has to stop a thread wherever it is in managed code. The spinners never reach a GC
    // poll, so only hijacking can stop them. Without that, the GC waits for the spinner to run
    // out, which takes seconds.
    private static int CheckGcWithBusyThread(ThreadStart spin)
    {
        s_stopSpinning = false;
        s_spinResult = -1;
        var spinner = new Thread(spin);
        spinner.Start();
        Thread.Sleep(10);

        long start = Environment.TickCount64;
        GC.Collect(GC.MaxGeneration, GCCollectionMode.Forced, blocking: true, compacting: true);
        long elapsed = Environment.TickCount64 - start;

        s_stopSpinning = true;
        if (!spinner.Join(5000))
            return 55;
        if (elapsed >= 500)
            return 56;
        return s_spinResult;
    }

    // The same with Main's task a priority above the spinner. FreeRTOS never switches to a
    // lower priority task while a higher one is ready, so both Thread.Start (which waits for
    // the new thread with Thread.Yield) and the GC have to block, not just yield, to let the
    // spinner run. CheckThreadPriority checks that AboveNormal is one FreeRTOS priority up.
    private static int CheckGcFromHigherPriority()
    {
        Thread.CurrentThread.Priority = ThreadPriority.AboveNormal;
        try
        {
            return CheckGcWithBusyThread(SpinWithoutCalls);
        }
        finally
        {
            Thread.CurrentThread.Priority = ThreadPriority.Normal;
        }
    }

    // Thread.Priority has to reach FreeRTOS, whether it's set before Start, on a running thread
    // from another thread, or on the current thread. Normal is the runtime's task priority and
    // each step is one FreeRTOS priority, down to the idle priority.
    private static int CheckThreadPriority()
    {
        uint normal = Rtos.GetPriority(IntPtr.Zero);
        if (Thread.CurrentThread.Priority != ThreadPriority.Normal)
            return 90;

        uint priorityAtStart = 0;
        var started = new Thread(() => priorityAtStart = Rtos.GetPriority(IntPtr.Zero)) { Priority = ThreadPriority.AboveNormal };
        started.Start();
        started.Join();
        if (priorityAtStart != normal + 1)
            return 91;

        uint priorityAfterChange = 0;
        using var changed = new ManualResetEvent(false);
        var running = new Thread(() =>
        {
            changed.WaitOne();
            priorityAfterChange = Rtos.GetPriority(IntPtr.Zero);
        });
        running.Start();
        running.Priority = ThreadPriority.Highest;
        ThreadPriority reported = running.Priority;
        changed.Set();
        running.Join();
        if (reported != ThreadPriority.Highest)
            return 92;
        if (priorityAfterChange != normal + 2)
            return 93;

        Thread.CurrentThread.Priority = ThreadPriority.Lowest;
        uint lowest = Rtos.GetPriority(IntPtr.Zero);
        Thread.CurrentThread.Priority = ThreadPriority.Normal;
        if (lowest != 0 || Rtos.GetPriority(IntPtr.Zero) != normal)
            return 94;
        return 0;
    }

    // SIO's CPUID register reads as the number of the core that reads it.
    private static readonly IntPtr s_sioCpuId = unchecked((IntPtr)(int)0xD0000000);
    private static int s_coresSeen;

    // Records the calling thread's core, for RunOnBothCores.
    private static void NoteCore() => Interlocked.Or(ref s_coresSeen, 1 << Marshal.ReadInt32(s_sioCpuId));

    // Runs `work` on two threads that start at the same moment, and returns its first failure
    // code. Main only waits meanwhile, so the SMP scheduler runs the two threads on different
    // cores at once. `work` calls NoteCore as it goes; if the threads never ran on both cores,
    // the check proves nothing, so this returns `notOnBothCores`.
    private static int RunOnBothCores(Func<int> work, int notOnBothCores)
    {
        s_coresSeen = 0;
        int ready = 0;
        int failure = 0;
        ThreadStart run = () =>
        {
            Interlocked.Increment(ref ready);
            while (Volatile.Read(ref ready) < 2)
            {
            }

            int result = work();
            if (result != 0)
                Interlocked.CompareExchange(ref failure, result, 0);
        };

        var first = new Thread(run);
        var second = new Thread(run);
        first.Start();
        second.Start();
        first.Join();
        second.Join();

        if (failure != 0)
            return failure;
        return s_coresSeen == 0b11 ? 0 : notOnBothCores;
    }

    private const int LockRounds = 20_000;
    private static readonly object s_lock = new();
    private static int s_lockedCount;

    // Two threads on different cores take the same lock over and over, so the lock's
    // compare-exchange has to work between cores. Now and then the holder keeps the lock for a
    // tick, so the other thread stops spinning and waits, and the other core has to wake it. A
    // count that comes out short means both threads were inside at once.
    private static int CheckLocksOnBothCores()
    {
        s_lockedCount = 0;
        int result = RunOnBothCores(() =>
        {
            for (int i = 0; i < LockRounds; i++)
            {
                if (i % 256 == 0)
                    NoteCore();
                lock (s_lock)
                {
                    s_lockedCount++;
                    if (i % 2048 == 0)
                        Thread.Sleep(1);
                }
            }
            return 0;
        }, 100);
        if (result != 0)
            return result;
        return s_lockedCount == 2 * LockRounds ? 0 : 101;
    }

    private const int InterlockedRounds = 20_000;
    // Just under 2^32, so the 64-bit counters carry into their high words partway through.
    private const long LongStart = uint.MaxValue - 1_000;
    private static int s_interlockedInt;
    private static long s_interlockedLong;
    private static long s_exchangedLong;

    // The 32-bit operations are exclusive loads and stores, which the RP2350 has to honor
    // between cores. ARMv8-M has none for 64 bits, so the 64-bit ones go through the runtime to
    // the glue's __sync_val_compare_and_swap_8, a critical section that the SMP kernel makes a
    // spinlock. Two threads on different cores count with each, and every count has to come out
    // exact.
    private static int CheckInterlockedOnBothCores()
    {
        s_interlockedInt = 0;
        s_interlockedLong = LongStart;
        s_exchangedLong = LongStart;
        int result = RunOnBothCores(() =>
        {
            for (int i = 0; i < InterlockedRounds; i++)
            {
                if (i % 256 == 0)
                    NoteCore();
                Interlocked.Increment(ref s_interlockedInt);
                Interlocked.Increment(ref s_interlockedLong);
                long seen;
                do
                {
                    seen = Interlocked.Read(ref s_exchangedLong);
                }
                while (Interlocked.CompareExchange(ref s_exchangedLong, seen + 1, seen) != seen);
            }
            return 0;
        }, 110);
        if (result != 0)
            return result;
        if (s_interlockedInt != 2 * InterlockedRounds)
            return 111;
        if (s_interlockedLong != LongStart + 2 * InterlockedRounds)
            return 112;
        return s_exchangedLong == LongStart + 2 * InterlockedRounds ? 0 : 113;
    }

    private const int AllocationRounds = 20_000;
    private const int RingSize = 128;

    // Two threads on different cores allocate as fast as they can, so GCs start on both cores,
    // and each one has to stop the other thread, usually while it runs on the other core. Each
    // thread keeps its newest nodes in a ring and checks each one as it replaces it, so a GC
    // that lost track of a live object, or of a reference between two, shows up as a wrong
    // value. Each round allocates about 110 bytes, over 4 MB in all, many times gen0's budget.
    private static int CheckGcWithBothCoresAllocating()
    {
        int collectionsBefore = GC.CollectionCount(0);
        int result = RunOnBothCores(AllocateAndCheckRing, 120);
        if (result != 0)
            return result;
        return GC.CollectionCount(0) - collectionsBefore >= 10 ? 0 : 122;
    }

    private static int AllocateAndCheckRing()
    {
        var ring = new Node[RingSize];
        for (int i = 0; i < AllocationRounds; i++)
        {
            if (i % 256 == 0)
                NoteCore();
            int slot = i % RingSize;
            Node? oldest = ring[slot];
            if (oldest != null && (oldest.Value != i - RingSize || oldest.Next?.Value != ~oldest.Value))
                return 121;

            // Garbage between a node and its child, so a compacting GC has to move the node.
            var child = new Node { Value = ~i };
            s_garbage = new byte[64];
            ring[slot] = new Node { Value = i, Next = child };
        }
        return 0;
    }

    // Reading packed data (BinaryPrimitives, a network packet) comes down to these. The M33
    // does unaligned single-register loads and stores in hardware, as long as nothing sets
    // CCR.UNALIGN_TRP. The multi-register ones always fault when unaligned, but ILC's ARM32
    // code only uses those on the stack. A float or double at an odd address needs
    // ReadUnaligned or WriteUnaligned, which ILC turns into integer loads and stores; a plain
    // VLDR or VSTR there faults, on Linux too.
    private static int CheckUnalignedAccess()
    {
        byte[] bytes = new byte[32];

        // Plain stores and loads, without IL's unaligned. prefix: one STR or LDR, or two for a
        // long.
        Unsafe.As<byte, int>(ref At(bytes, 1)) = 0x04030201;
        Unsafe.As<byte, long>(ref At(bytes, 5)) = 0x0C0B0A0908070605;
        for (int i = 0; i < 13; i++)
        {
            if (bytes[i] != i)
                return 130;
        }
        if (Unsafe.As<byte, int>(ref At(bytes, 3)) != 0x06050403 ||
            Unsafe.As<byte, long>(ref At(bytes, 1)) != 0x0807060504030201)
            return 131;

        Unsafe.WriteUnaligned(ref At(bytes, 13), 1.5f);
        Unsafe.WriteUnaligned(ref At(bytes, 19), -2.25);
        if (Unsafe.ReadUnaligned<float>(ref At(bytes, 13)) != 1.5f)
            return 132;
        if (Unsafe.ReadUnaligned<double>(ref At(bytes, 19)) != -2.25)
            return 133;
        return 0;
    }

    // Hands back a reference ILC can't see through, so it compiles each access the way it
    // would for any address and can't fold a load into the store before it.
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static ref byte At(byte[] bytes, int index) => ref bytes[index];

    private static Node? s_spinNode;

    // A loop that makes no calls is a GC safe point all the way through, so the GC moves the
    // thread to a place where it waits for the GC, then resumes it where it was.
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void SpinWithoutCalls()
    {
        // Garbage ahead of the node, so the compacting GC moves it while the loop holds it in
        // a register. The static keeps ILC from optimizing the node away.
        s_garbage = new byte[256];
        var node = new Node { Value = 3 };
        s_spinNode = node;
        s_garbage = null;

        int i = 0;
        int sum = 0;
        for (; i < 50_000_000 && !s_stopSpinning; i++)
            sum += node.Value;

        // The loop's registers have to come back intact, with node updated to where the GC
        // moved it.
        s_spinResult = sum == i * 3 && node == s_spinNode && node.Value == 3 ? 0 : 57;
    }

    // Spends most of its time in Mix, which has no calls and no loop, so it has no GC safe
    // points. The GC stops the thread by hijacking Mix's return address instead.
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void SpinWithCalls()
    {
        int i = 0;
        uint sum = 0;
        for (; i < 5_000_000 && !s_stopSpinning; i++)
            sum += Mix((uint)i);

        // The same sum again, with no GC in the way. The hijack has to keep Mix's return value
        // and the loop's registers.
        uint expected = 0;
        for (int j = 0; j < i; j++)
            expected += Mix((uint)j);

        s_spinResult = sum == expected ? 0 : 57;
    }

    // xorshift rounds.
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static uint Mix(uint x)
    {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        return x;
    }

    // Work items run on the thread pool's worker threads.
    private static int CheckThreadPool()
    {
        using var done = new ManualResetEventSlim();
        bool ranOnPoolThread = false;
        ThreadPool.QueueUserWorkItem(_ =>
        {
            ranOnPoolThread = Thread.CurrentThread.IsThreadPoolThread;
            done.Set();
        });

        if (!done.Wait(5000))
            return 60;
        if (!ranOnPoolThread)
            return 61;

        Task<int> task = Task.Run(() => 6 * 7);
        if (!task.Wait(5000))
            return 62;
        if (task.Result != 42)
            return 63;
        return 0;
    }

    // Timer callbacks and Task.Delay both run off the thread pool's timer thread.
    private static int CheckTimers()
    {
        using var fired = new ManualResetEventSlim();
        using var timer = new Timer(_ => fired.Set(), null, 50, Timeout.Infinite);
        if (!fired.Wait(5000))
            return 64;

        long start = Environment.TickCount64;
        if (!Task.Delay(100).Wait(5000))
            return 65;
        if (Environment.TickCount64 - start < 90)
            return 66;
        return 0;
    }

    private interface IAdder
    {
        int Add(int a, int b);
    }

    // Two implementations, out of line, so the compiler can't turn the calls into direct ones.
    private sealed class Adder : IAdder
    {
        [MethodImpl(MethodImplOptions.NoInlining)]
        public int Add(int a, int b) => a + b;
    }

    private sealed class OtherAdder : IAdder
    {
        [MethodImpl(MethodImplOptions.NoInlining)]
        public int Add(int a, int b) => b + a;
    }

    private static readonly IAdder[] s_adders = [new Adder(), new OtherAdder()];
    private static int s_badAdds;

    // An interface call goes through a runtime stub that keeps two of the call's arguments in
    // memory for a few instructions. Main and another thread make interface calls back to back,
    // so the scheduler switches between them every tick, and interrupts land all over those
    // stubs. An interrupt stacks its registers on the task's stack, so if a stub kept anything
    // below the stack pointer, an argument comes back wrong and so does the sum.
    private static int CheckInterfaceCallsWhileSwitching()
    {
        s_badAdds = 0;
        var other = new Thread(AddInALoop);
        other.Start();
        AddInALoop();
        if (!other.Join(10000))
            return 70;

        return s_badAdds == 0 ? 0 : 71;
    }

    private static void AddInALoop()
    {
        for (int i = 0; i < 500_000; i++)
        {
            if (s_adders[i & 1].Add(i, 7) != i + 7)
                Interlocked.Increment(ref s_badAdds);
        }
    }

    private delegate int AddCallback(int a, int b);

    // A function pointer for a delegate, which is how C code calls back into C#, is a thunk the
    // runtime writes into RAM. The thunk hands the runtime's common stub its data address on
    // the stack, so an interrupt landing in the thunk must not be able to change it. C code
    // (app_callback.c) calls the delegate through its pointer 100,000 times with a fast timer
    // interrupting it, so interrupts land all over the thunk. If the address gets clobbered,
    // the run ends in a HardFault in RhCommonStub instead of failing the check.
    private static int CheckCallbacksFromC()
    {
        AddCallback add = (a, b) => a + b;
        IntPtr pointer = Marshal.GetFunctionPointerForDelegate(add);
        uint wrong = Callbacks.CallAddRepeatedly(pointer, 100_000);
        GC.KeepAlive(add);
        return wrong == 0 ? 0 : 72;
    }

    // Main has no synchronization context, so each await resumes on a thread pool thread.
    private static int CheckAsync()
    {
        Task<int> task = AddAfterAwaitsAsync(20, 22);
        if (!task.Wait(5000))
            return 67;
        if (task.Result != 42)
            return 68;
        return 0;
    }

    private static async Task<int> AddAfterAwaitsAsync(int a, int b)
    {
        await Task.Delay(10);
        int sum = await Task.Run(() => a + b);
        await Task.Yield();
        return sum;
    }

    // Regex and System.Text.Json ask TryEnsureSufficientExecutionStack before they recurse. It
    // has to say yes with most of the stack free, and say no while there's still room to throw
    // and catch an exception and run a GC, on the 16 KB managed task and on an 8 KB thread. Not
    // leaving that room is a stack overflow, which ends the run.
    private static int CheckExecutionStack()
    {
        int result = CheckExecutionStackOnCurrentThread(failureCode: 80);
        if (result != 0)
            return result;

        var thread = new Thread(() => result = CheckExecutionStackOnCurrentThread(failureCode: 82));
        thread.Start();
        thread.Join();
        return result;
    }

    private static int CheckExecutionStackOnCurrentThread(int failureCode)
    {
        if (!RuntimeHelpers.TryEnsureSufficientExecutionStack())
            return failureCode;
        if (RecurseWhileStackIsSufficient() == 0)
            return failureCode + 1;
        return 0;
    }

    // Returns how many calls deep it got. Not a tail call, since it adds to the result.
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int RecurseWhileStackIsSufficient()
    {
        if (RuntimeHelpers.TryEnsureSufficientExecutionStack())
            return RecurseWhileStackIsSufficient() + 1;

        try
        {
            RuntimeHelpers.EnsureSufficientExecutionStack();
        }
        catch (InsufficientExecutionStackException)
        {
            // The handler runs on top of the exception dispatch's frames, so a GC here goes
            // deeper than either one alone.
            GC.Collect();
        }

        return 0;
    }

    // C functions linked into the image: gpio_init straight from the Pico SDK, the rest from
    // app_gpio.c. App.csproj lists "pico" under DirectPInvoke, so ILC calls them directly.
    private static class Gpio
    {
        private const string Library = "pico";

        [DllImport(Library, EntryPoint = "gpio_init")]
        public static extern void Init(uint gpio);

        [DllImport(Library, EntryPoint = "app_gpio_led_pin")]
        public static extern uint LedPin();

        [DllImport(Library, EntryPoint = "app_gpio_set_dir")]
        public static extern void SetDir(uint gpio, uint output);

        [DllImport(Library, EntryPoint = "app_gpio_put")]
        public static extern void Put(uint gpio, uint value);

        [DllImport(Library, EntryPoint = "app_gpio_get")]
        public static extern uint Get(uint gpio);
    }

    // From app_callback.c.
    private static class Callbacks
    {
        [DllImport("pico", EntryPoint = "app_call_add_repeatedly")]
        public static extern uint CallAddRepeatedly(IntPtr add, uint count);
    }

    // FreeRTOS kernel functions, also linked into the image. A null task is the calling one.
    private static class Rtos
    {
        private const string Library = "pico";

        [DllImport(Library, EntryPoint = "uxTaskPriorityGet")]
        public static extern uint GetPriority(IntPtr task);
    }
}

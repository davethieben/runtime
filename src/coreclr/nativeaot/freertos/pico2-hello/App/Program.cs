using System;
using System.Runtime.CompilerServices;

// Returns 42 when every check passes. Other values say which check failed.
static class Program
{
    static int Main()
    {
        int result = CheckGarbageCollection();
        if (result != 0)
            return result;

        result = CheckExceptions();
        if (result != 0)
            return result;

        result = CheckNullReference();
        if (result != 0)
            return result;

        return 42;
    }

    private sealed class Node
    {
        public Node? Next;
        public int Value;
    }

    // Garbage goes through a static so the compiler can't stack-allocate it away.
    private static byte[]? s_garbage;

    // Builds a list while churning garbage, so gen0 fills up and the GC runs (and compacts)
    // several times with the list only reachable from this method's frame.
    private static int CheckGarbageCollection()
    {
        const int NodeCount = 1000;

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

    // ILC doesn't emit a null check here; it counts on the load from near address 0 faulting.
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

        return 0;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int ReadValue(Node? node) => node!.Value;

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void WriteValue(Node? node, int value) => node!.Value = value;
}

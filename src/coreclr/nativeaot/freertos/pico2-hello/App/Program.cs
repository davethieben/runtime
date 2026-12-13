using System;

static class Program
{
    private sealed class Node
    {
        public Node? Next;
        public int Value;
    }

    // Garbage goes through a static so the compiler can't stack-allocate it away.
    private static byte[]? s_garbage;

    // Builds a list while churning garbage, so gen0 fills up and the GC runs (and compacts)
    // several times with the list only reachable from this method's frame. Returns 42 when
    // every node survived intact; other values say what went wrong.
    static int Main()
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
        return 42;
    }
}

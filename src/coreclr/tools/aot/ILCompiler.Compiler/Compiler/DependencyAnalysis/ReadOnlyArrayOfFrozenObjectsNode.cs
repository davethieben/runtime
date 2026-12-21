// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using Internal.Text;

namespace ILCompiler.DependencyAnalysis
{
    /// <summary>
    /// The frozen objects that the runtime never writes to (see FrozenObjectNode.IsReadOnly), in
    /// read-only data so a microcontroller image can keep them in flash. The rest stay in
    /// ArrayOfFrozenObjectsNode.
    /// </summary>
    public sealed class ReadOnlyArrayOfFrozenObjectsNode : ArrayOfFrozenObjectsNode
    {
        public override void AppendMangledName(NameMangler nameMangler, Utf8StringBuilder sb)
            => sb.Append(nameMangler.CompilationUnitPrefix).Append("__ReadOnlyFrozenSegmentStart"u8);

        protected override bool Contains(FrozenObjectNode node, NodeFactory factory) => node.IsReadOnly(factory);

        protected override ObjectNodeSection GetDehydratedSection(NodeFactory factory) => ObjectNodeSection.ReadOnlyDataSection;

        public override int ClassCode => 1209512867;
    }
}

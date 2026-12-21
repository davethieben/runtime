// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using Internal.NativeFormat;
using Internal.Text;
using Internal.TypeSystem;

namespace ILCompiler.DependencyAnalysis
{
    public sealed class FrozenStringNode : FrozenObjectNode
    {
        private string _data;
        private readonly DefType _stringType;

        public FrozenStringNode(string data, CompilerTypeSystemContext context)
        {
            _data = data;
            _stringType = context.GetWellKnownType(WellKnownType.String);
        }

        public override void AppendMangledName(NameMangler nameMangler, Utf8StringBuilder sb)
        {
            sb.Append(nameMangler.CompilationUnitPrefix).Append("__Str_"u8).Append(nameMangler.GetMangledStringName(_data));
        }

        protected override int ContentSize => _stringType.Context.Target.PointerSize + sizeof(int) + (_data.Length + 1) * sizeof(char);

        public override bool IsReadOnly(NodeFactory factory) => factory.MetadataManager.AreStringLiteralsReadOnly;

        protected override void EncodeHeader(ref ObjectDataBuilder dataBuilder, NodeFactory factory)
        {
            if (!IsReadOnly(factory))
            {
                base.EncodeHeader(ref dataBuilder, factory);
                return;
            }

            // The runtime can't store an identity hash code (RuntimeHelpers.GetHashCode) in a
            // read-only header, so store one now. The runtime only uses the last four bytes of
            // the header.
            dataBuilder.EmitZeros(factory.Target.PointerSize - sizeof(int));
            dataBuilder.EmitInt(GetHeaderWithHashCode());
        }

        // Uses the bit layout from ObjectHeader.cs in NativeAOT's CoreLib.
        private int GetHeaderWithHashCode()
        {
            const int IsHashOrSyncBlockIndex = 1 << 27;
            const int IsHashCode = 1 << 26;
            const int HashCodeMask = IsHashCode - 1;

            // The runtime treats a zero hash code as not assigned yet.
            int hashCode = TypeHashingAlgorithms.ComputeNameHashCode(_data) & HashCodeMask;
            if (hashCode == 0)
                hashCode = 1;

            return IsHashOrSyncBlockIndex | IsHashCode | hashCode;
        }

        public override void EncodeContents(ref ObjectDataBuilder dataBuilder, NodeFactory factory, bool relocsOnly)
        {
            dataBuilder.EmitPointerReloc(factory.ConstructedTypeSymbol(ObjectType));

            dataBuilder.EmitInt(_data.Length);

            foreach (char c in _data)
            {
                dataBuilder.EmitShort((short)c);
            }

            // Null-terminate for friendliness with interop
            dataBuilder.EmitShort(0);
        }

        protected override string GetName(NodeFactory factory) => this.GetMangledName(factory.NameMangler);

        public override int ClassCode => -1733946122;

        public override int CompareToImpl(ISortableNode other, CompilerComparer comparer)
        {
            return string.CompareOrdinal(_data, ((FrozenStringNode)other)._data);
        }

        public string Data => _data;

        public override int? ArrayLength => _data.Length;

        public override bool IsKnownImmutable => true;

        public override TypeDesc ObjectType => _stringType;

        public override string ToString() => $"\"{_data}\"";
    }
}

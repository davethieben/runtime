// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Reflection.Runtime.General;
using System.Runtime.CompilerServices;

using Internal.Metadata.NativeFormat;
using Internal.NativeFormat;
using Internal.Runtime;
using Internal.Runtime.Augments;
using Internal.Runtime.TypeLoader;
using Internal.TypeSystem;

using Debug = System.Diagnostics.Debug;
using ReflectionExecution = Internal.Reflection.Execution.ReflectionExecution;

namespace Internal.StackTraceMetadata
{
    /// <summary>
    /// This helper class is used to resolve non-reflectable method names using a special
    /// compiler-generated metadata blob to enhance quality of exception call stacks
    /// in situations where symbol information is not available.
    /// </summary>
    internal static class StackTraceMetadata
    {
        /// <summary>
        /// Module address-keyed map of per-module method name resolvers.
        /// </summary>
        private static PerModuleMethodNameResolverHashtable _perModuleMethodNameResolverHashtable;

        /// <summary>
        /// Eager startup initialization of stack trace metadata support creates
        /// the per-module method name resolver hashtable and registers the runtime augment
        /// for metadata-based stack trace resolution.
        /// </summary>
        internal static void Initialize()
        {
            _perModuleMethodNameResolverHashtable = new PerModuleMethodNameResolverHashtable();
            RuntimeAugments.InitializeStackTraceMetadataSupport(new StackTraceMetadataCallbacksImpl());
        }

        [Intrinsic]
        [AnalysisCharacteristic]
        internal static extern bool StackTraceHiddenMetadataPresent();

        /// <summary>
        /// Locate the containing module for a method and try to resolve its name based on start address.
        /// </summary>
        public static unsafe string GetMethodNameFromStartAddressIfAvailable(IntPtr methodStartAddress, out bool isStackTraceHidden)
        {
            IntPtr moduleStartAddress = RuntimeAugments.GetOSModuleFromPointer(methodStartAddress);
            int rva = (int)((byte*)methodStartAddress - (byte*)moduleStartAddress);
            foreach (NativeFormatModuleInfo moduleInfo in ModuleList.EnumerateModules())
            {
                if (moduleInfo.Handle.OsModuleBase == moduleStartAddress)
                {
                    PerModuleMethodNameResolver resolver = _perModuleMethodNameResolverHashtable.GetOrCreateValue(moduleInfo.Handle.GetIntPtrUNSAFE());
                    if (resolver.TryGetStackTraceData(rva, out var data))
                    {
                        isStackTraceHidden = data.IsHidden;
                        if (data.OwningType.IsNil)
                        {
                            Debug.Assert(data.Name.IsNil && data.Signature.IsNil);
                            Debug.Assert(isStackTraceHidden);
                            return null;
                        }
                        return MethodNameFormatter.FormatMethodName(resolver.Reader, data.OwningType, data.Name, data.Signature, data.GenericArguments);
                    }
                }
            }

            isStackTraceHidden = false;

            // We haven't found information in the stack trace metadata tables, but maybe reflection will have this
            if (ReflectionExecution.TryGetMethodMetadataFromStartAddress(methodStartAddress,
                out MetadataReader reader,
                out TypeDefinitionHandle typeHandle,
                out MethodHandle methodHandle))
            {
                if (StackTraceHiddenMetadataPresent())
                {
                    foreach (CustomAttributeHandle cah in reader.GetTypeDefinition(typeHandle).CustomAttributes)
                    {
                        if (cah.IsCustomAttributeOfType(reader, ["System", "Diagnostics"], "StackTraceHiddenAttribute"))
                        {
                            isStackTraceHidden = true;
                            break;
                        }
                    }

                    foreach (CustomAttributeHandle cah in reader.GetMethod(methodHandle).CustomAttributes)
                    {
                        if (cah.IsCustomAttributeOfType(reader, ["System", "Diagnostics"], "StackTraceHiddenAttribute"))
                        {
                            isStackTraceHidden = true;
                            break;
                        }
                    }
                }

                return MethodNameFormatter.FormatMethodName(reader, typeHandle, methodHandle);
            }

            return null;
        }

        public static unsafe DiagnosticMethodInfo? GetDiagnosticMethodInfoFromStartAddressIfAvailable(IntPtr methodStartAddress)
        {
            IntPtr moduleStartAddress = RuntimeAugments.GetOSModuleFromPointer(methodStartAddress);
            int rva = (int)((byte*)methodStartAddress - (byte*)moduleStartAddress);
            foreach (NativeFormatModuleInfo moduleInfo in ModuleList.EnumerateModules())
            {
                if (moduleInfo.Handle.OsModuleBase == moduleStartAddress)
                {
                    PerModuleMethodNameResolver resolver = _perModuleMethodNameResolverHashtable.GetOrCreateValue(moduleInfo.Handle.GetIntPtrUNSAFE());
                    if (resolver.TryGetStackTraceData(rva, out var data))
                    {
                        if (data.OwningType.IsNil)
                        {
                            Debug.Assert(data.Name.IsNil && data.Signature.IsNil);
                            return null;
                        }
                        return new DiagnosticMethodInfo(
                            resolver.Reader.GetString(data.Name),
                            MethodNameFormatter.FormatReflectionNotationTypeName(resolver.Reader, data.OwningType),
                            FormatAssemblyName(resolver.Reader, data.OwningType)
                            );
                    }
                }
            }

            // We haven't found information in the stack trace metadata tables, but maybe reflection will have this
            if (ReflectionExecution.TryGetMethodMetadataFromStartAddress(methodStartAddress,
                out MetadataReader reader,
                out TypeDefinitionHandle typeHandle,
                out MethodHandle methodHandle))
            {
                return new DiagnosticMethodInfo(
                            reader.GetString(reader.GetMethod(methodHandle).Name),
                            MethodNameFormatter.FormatReflectionNotationTypeName(reader, typeHandle),
                            FormatAssemblyName(reader, typeHandle)
                            );
            }

            return null;
        }

        private static string FormatAssemblyName(MetadataReader reader, Handle handle)
        {
            switch (handle.HandleType)
            {
                case HandleType.TypeDefinition:
                    TypeDefinition typeDef = reader.GetTypeDefinition(handle.ToTypeDefinitionHandle(reader));
                    TypeDefinitionHandle enclosingTypeDef = typeDef.EnclosingType;
                    if (!enclosingTypeDef.IsNil)
                        return FormatAssemblyName(reader, enclosingTypeDef);
                    return FormatAssemblyName(reader, typeDef.NamespaceDefinition);
                case HandleType.TypeReference:
                    TypeReference typeRef = reader.GetTypeReference(handle.ToTypeReferenceHandle(reader));
                    return FormatAssemblyName(reader, typeRef.ParentNamespaceOrType);
                case HandleType.TypeSpecification:
                    TypeSpecification typeSpec = reader.GetTypeSpecification(handle.ToTypeSpecificationHandle(reader));
                    return FormatAssemblyName(reader, typeSpec.Signature);
                case HandleType.TypeInstantiationSignature:
                    TypeInstantiationSignature typeInst = reader.GetTypeInstantiationSignature(handle.ToTypeInstantiationSignatureHandle(reader));
                    return FormatAssemblyName(reader, typeInst.GenericType);
                case HandleType.NamespaceDefinition:
                    NamespaceDefinition nsDef = reader.GetNamespaceDefinition(handle.ToNamespaceDefinitionHandle(reader));
                    return FormatAssemblyName(reader, nsDef.ParentScopeOrNamespace);
                case HandleType.NamespaceReference:
                    NamespaceReference nsRef = reader.GetNamespaceReference(handle.ToNamespaceReferenceHandle(reader));
                    return FormatAssemblyName(reader, nsRef.ParentScopeOrNamespace);
                case HandleType.ScopeDefinition:
                    return FormatAssemblyName(reader, handle.ToScopeDefinitionHandle(reader));
                case HandleType.ScopeReference:
                    return FormatAssemblyName(reader, handle.ToScopeReferenceHandle(reader));
                default:
                    return "<unknown>";
            }
        }

        private static string FormatAssemblyName(MetadataReader reader, ScopeDefinitionHandle handle)
        {
            ScopeDefinition scopeDef = reader.GetScopeDefinition(handle);
            return $"{reader.GetString(scopeDef.Name)}, Version={scopeDef.MajorVersion}.{scopeDef.MinorVersion}.{scopeDef.BuildNumber}.{scopeDef.RevisionNumber}";
        }

        private static string FormatAssemblyName(MetadataReader reader, ScopeReferenceHandle handle)
        {
            ScopeReference scopeRef = reader.GetScopeReference(handle);
            return $"{reader.GetString(scopeRef.Name)}, Version={scopeRef.MajorVersion}.{scopeRef.MinorVersion}.{scopeRef.BuildNumber}.{scopeRef.RevisionNumber}";
        }

        /// <summary>
        /// This hashtable supports mapping from module start addresses to per-module method name resolvers.
        /// </summary>
        private sealed class PerModuleMethodNameResolverHashtable : LockFreeReaderHashtable<IntPtr, PerModuleMethodNameResolver>
        {
            /// <summary>
            /// Given a key, compute a hash code. This function must be thread safe.
            /// </summary>
            protected override int GetKeyHashCode(IntPtr key)
            {
                return key.GetHashCode();
            }

            /// <summary>
            /// Given a value, compute a hash code which would be identical to the hash code
            /// for a key which should look up this value. This function must be thread safe.
            /// This function must also not cause additional hashtable adds.
            /// </summary>
            protected override int GetValueHashCode(PerModuleMethodNameResolver value)
            {
                return GetKeyHashCode(value.ModuleAddress);
            }

            /// <summary>
            /// Compare a key and value. If the key refers to this value, return true.
            /// This function must be thread safe.
            /// </summary>
            protected override bool CompareKeyToValue(IntPtr key, PerModuleMethodNameResolver value)
            {
                return key == value.ModuleAddress;
            }

            /// <summary>
            /// Compare a value with another value. Return true if values are equal.
            /// This function must be thread safe.
            /// </summary>
            protected override bool CompareValueToValue(PerModuleMethodNameResolver value1, PerModuleMethodNameResolver value2)
            {
                return value1.ModuleAddress == value2.ModuleAddress;
            }

            /// <summary>
            /// Create a new value from a key. Must be threadsafe. Value may or may not be added
            /// to collection. Return value must not be null.
            /// </summary>
            protected override PerModuleMethodNameResolver CreateValueFromKey(IntPtr key)
            {
                return new PerModuleMethodNameResolver(key);
            }
        }

        /// <summary>
        /// Implementation of stack trace metadata callbacks.
        /// </summary>
        private sealed class StackTraceMetadataCallbacksImpl : StackTraceMetadataCallbacks
        {
            public override DiagnosticMethodInfo TryGetDiagnosticMethodInfoFromStartAddress(nint methodStartAddress)
            {
                return GetDiagnosticMethodInfoFromStartAddressIfAvailable(methodStartAddress);
            }

            public override string TryGetMethodNameFromStartAddress(IntPtr methodStartAddress, out bool isStackTraceHidden)
            {
                return GetMethodNameFromStartAddressIfAvailable(methodStartAddress, out isStackTraceHidden);
            }
        }

        /// <summary>
        /// Method name resolver for a single binary module
        /// </summary>
        private sealed class PerModuleMethodNameResolver
        {
            /// <summary>
            /// Start address of the module in question.
            /// </summary>
            private readonly IntPtr _moduleAddress;

            /// <summary>
            /// Dictionary mapping method RVA's to tokens within the metadata blob. Null when the
            /// module has no stack trace metadata, or when copying the table would take too much
            /// of the GC heap (see <see cref="IsCopyWorthItsMemory"/>).
            /// </summary>
            private readonly StackTraceData[] _stacktraceDatas;

            /// <summary>
            /// The encoded RVA-to-token table that <see cref="_stacktraceDatas"/> is decoded from.
            /// </summary>
            private readonly unsafe byte* _rvaToTokenMap;
            private readonly uint _rvaToTokenMapLength;
            private readonly IntPtr _osModuleBase;

            /// <summary>
            /// Metadata reader for the stack trace metadata.
            /// </summary>
            public readonly MetadataReader Reader;

            /// <summary>
            /// Publicly exposed module address property.
            /// </summary>
            public IntPtr ModuleAddress { get { return _moduleAddress; } }

            /// <summary>
            /// Construct the per-module resolver by looking up the necessary blobs.
            /// </summary>
            public unsafe PerModuleMethodNameResolver(IntPtr moduleAddress)
            {
                _moduleAddress = moduleAddress;

                TypeManagerHandle handle = new TypeManagerHandle(moduleAddress);
                ModuleInfo moduleInfo;
                if (!ModuleList.Instance.TryGetModuleInfoByHandle(handle, out moduleInfo))
                {
                    // Module not found
                    return;
                }

                NativeFormatModuleInfo nativeFormatModuleInfo = moduleInfo as NativeFormatModuleInfo;
                if (nativeFormatModuleInfo == null)
                {
                    // It is not a native format module
                    return;
                }

                byte *metadataBlob;
                uint metadataBlobSize;

                byte *rvaToTokenMapBlob;
                uint rvaToTokenMapBlobSize;

                if (nativeFormatModuleInfo.TryFindBlob(
                        (int)ReflectionMapBlob.EmbeddedMetadata,
                        out metadataBlob,
                        out metadataBlobSize) &&
                    nativeFormatModuleInfo.TryFindBlob(
                        (int)ReflectionMapBlob.BlobIdStackTraceMethodRvaToTokenMapping,
                        out rvaToTokenMapBlob,
                        out rvaToTokenMapBlobSize))
                {
                    Reader = new MetadataReader(new IntPtr(metadataBlob), (int)metadataBlobSize);

                    _rvaToTokenMap = rvaToTokenMapBlob + sizeof(int);
                    _rvaToTokenMapLength = rvaToTokenMapBlobSize - sizeof(int);
                    _osModuleBase = handle.OsModuleBase;

                    int entryCount = *(int*)rvaToTokenMapBlob;
                    if (IsCopyWorthItsMemory(entryCount))
                    {
                        _stacktraceDatas = new StackTraceData[entryCount];
                        PopulateRvaToTokenMap();
                    }
                }
            }

            /// <summary>
            /// The sorted copy makes each lookup a binary search, but it takes 20 bytes per method
            /// for as long as the process runs. Where that's a big share of what the GC has, like on
            /// a microcontroller with a few hundred KB of heap, lookups scan the encoded table
            /// instead, which is slower but doesn't take any memory.
            /// </summary>
            private static unsafe bool IsCopyWorthItsMemory(int entryCount)
                => (long)entryCount * sizeof(StackTraceData) <= GC.GetGCMemoryInfo().TotalAvailableMemoryBytes / 16;

            /// <summary>
            /// Construct the dictionary mapping method RVAs to stack trace metadata tokens
            /// within a single binary module.
            /// </summary>
            private unsafe void PopulateRvaToTokenMap()
            {
                var entries = new StackTraceDataReader(Reader, _osModuleBase, _rvaToTokenMap, _rvaToTokenMapLength);

                int current = 0;
                while (entries.TryRead(out StackTraceData data))
                {
                    _stacktraceDatas[current++] = data;
                }

                Debug.Assert(current == _stacktraceDatas.Length);

                Array.Sort(_stacktraceDatas);
            }

            /// <summary>
            /// Try to resolve method name based on its address using the stack trace metadata
            /// </summary>
            public unsafe bool TryGetStackTraceData(int rva, out StackTraceData data)
            {
                if (_stacktraceDatas != null)
                {
                    int index = Array.BinarySearch(_stacktraceDatas, new StackTraceData() { Rva = rva });
                    if (index >= 0)
                    {
                        data = _stacktraceDatas[index];
                        return true;
                    }
                }
                else
                {
                    // Also covers a module without stack trace metadata, whose table is empty.
                    var entries = new StackTraceDataReader(Reader, _osModuleBase, _rvaToTokenMap, _rvaToTokenMapLength);
                    while (entries.TryRead(out data))
                    {
                        if (data.Rva == rva)
                            return true;
                    }
                }

                // Method RVA not found in the map
                data = default;
                return false;
            }

            /// <summary>
            /// Reads the entries of the encoded RVA-to-token table in order. Each entry only stores
            /// what changed from the one before it, so the table can't be read from the middle.
            /// </summary>
            private unsafe struct StackTraceDataReader
            {
                private readonly MetadataReader _reader;
                private readonly IntPtr _osModuleBase;
                private readonly byte* _end;
                private byte* _current;

                private Handle _owningType;
                private MethodSignatureHandle _signature;
                private ConstantStringValueHandle _name;
                private ConstantStringArrayHandle _methodInst;

                public StackTraceDataReader(MetadataReader reader, IntPtr osModuleBase, byte* map, uint length)
                {
                    _reader = reader;
                    _osModuleBase = osModuleBase;
                    _current = map;
                    _end = map + length;
                }

                public bool TryRead(out StackTraceData data)
                {
                    if (_current >= _end)
                    {
                        data = default;
                        return false;
                    }

                    byte command = *_current++;

                    if ((command & StackTraceDataCommand.UpdateOwningType) != 0)
                    {
                        _owningType = Handle.FromIntToken((int)NativePrimitiveDecoder.ReadUInt32(ref _current));
                        Debug.Assert((command & StackTraceDataCommand.IsStackTraceHidden) != 0 ||
                            _owningType.HandleType is HandleType.TypeDefinition or HandleType.TypeReference or HandleType.TypeSpecification);
                    }

                    if ((command & StackTraceDataCommand.UpdateName) != 0)
                    {
                        _name = new Handle(HandleType.ConstantStringValue, (int)NativePrimitiveDecoder.DecodeUnsigned(ref _current)).ToConstantStringValueHandle(_reader);
                    }

                    if ((command & StackTraceDataCommand.UpdateSignature) != 0)
                    {
                        _signature = new Handle(HandleType.MethodSignature, (int)NativePrimitiveDecoder.DecodeUnsigned(ref _current)).ToMethodSignatureHandle(_reader);
                        _methodInst = default;
                    }

                    if ((command & StackTraceDataCommand.UpdateGenericSignature) != 0)
                    {
                        _signature = new Handle(HandleType.MethodSignature, (int)NativePrimitiveDecoder.DecodeUnsigned(ref _current)).ToMethodSignatureHandle(_reader);
                        _methodInst = new Handle(HandleType.ConstantStringArray, (int)NativePrimitiveDecoder.DecodeUnsigned(ref _current)).ToConstantStringArrayHandle(_reader);
                    }

                    void* pMethod = ReadRelPtr32(_current);
                    _current += sizeof(int);

                    Debug.Assert((nint)pMethod > _osModuleBase);
                    int methodRva = (int)((nint)pMethod - _osModuleBase);

                    data = new StackTraceData
                    {
                        Rva = methodRva,
                        IsHidden = (command & StackTraceDataCommand.IsStackTraceHidden) != 0,
                        OwningType = _owningType,
                        Name = _name,
                        Signature = _signature,
                        GenericArguments = _methodInst,
                    };
                    return true;

                    static void* ReadRelPtr32(byte* address)
                        => address + *(int*)address;
                }
            }

            public struct StackTraceData : IComparable<StackTraceData>
            {
                private const int IsHiddenFlag = 0x2;

                private readonly int _rvaAndIsHiddenBit;

                public int Rva
                {
                    get => _rvaAndIsHiddenBit & ~IsHiddenFlag;
                    init
                    {
                        Debug.Assert((value & IsHiddenFlag) == 0);
                        _rvaAndIsHiddenBit = value | (_rvaAndIsHiddenBit & IsHiddenFlag);
                    }
                }
                public bool IsHidden
                {
                    get => (_rvaAndIsHiddenBit & IsHiddenFlag) != 0;
                    init
                    {
                        if (value)
                            _rvaAndIsHiddenBit |= IsHiddenFlag;
                    }
                }
                public Handle OwningType { get; init; }
                public ConstantStringValueHandle Name { get; init; }
                public MethodSignatureHandle Signature { get; init; }
                public ConstantStringArrayHandle GenericArguments { get; init; }

                public int CompareTo(StackTraceData other) => Rva.CompareTo(other.Rva);
            }
        }
    }
}

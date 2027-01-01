// A library as a server of OpenDream sends it, with only the types that robust/world.cpp and robust/looks.cpp ask for by
// name. Written for the tests; the numbers and the order are its own, since a server's build decides those.
//
// OpenDreamShared.dll beside it is this file, built in this folder with the .NET 10 SDK. SDK is `dotnet --list-sdks`' folder
// of that version, CORE the shared framework's (Microsoft.NETCore.App/10.*), ENGINE one with Robust.Shared.dll 299.2.2:
//
//   dotnet $SDK/Roslyn/bincore/csc.dll -nologo -noconfig -nostdlib -deterministic -optimize -nullable -target:library \
//     -pathmap:"$PWD"=. -out:OpenDreamShared.dll -r:$CORE/System.Runtime.dll -r:$CORE/System.Private.CoreLib.dll \
//     -r:$ENGINE/Robust.Shared.dll -r:$ENGINE/Robust.Shared.Maths.dll types.cs
using System;
using System.Numerics;
using System.Reflection;
using Robust.Shared.GameObjects;
using Robust.Shared.Serialization;

[assembly: AssemblyVersion("1.0.0.0")]

namespace OpenDreamShared.Dream {
    public enum HorizontalAnchor { West, Left, Center, East, Right }
    public enum VerticalAnchor { South, Bottom, Center, North, Top }

    [Flags]
    public enum DreamValueType { Anything = 0, Null = 1, Text = 2, Obj = 4, Mob = 8, Turf = 16, Num = 32 }

    public enum IconAppearanceProperty : byte {
        Name, Id, Icon, IconState, Direction, DoesntInheritDirection, PixelOffset, Color, Alpha, Layer, Plane, AppearanceFlags,
        Invisibility, Overlays, VisContents, Verbs, Filters, Transform, Unheard = 200, End = 255
    }

    [Serializable, NetSerializable]
    public sealed class ScreenLocation {
        public HorizontalAnchor HorizontalAnchor;
        public VerticalAnchor VerticalAnchor;
        public int X, Y, PixelOffsetX, PixelOffsetY;
        public ScreenLocation? Range;
        public string? MapControl;
    }

    [Serializable, NetSerializable]
    public struct ClientObjectReference {
        public enum RefType { Client, Turf, Entity }
        public RefType Type { get; set; }
        public NetEntity Entity;
        public int TurfX, TurfY, TurfZ;
    }

    [Serializable, NetSerializable]
    public abstract class DreamFilter {
        public string? FilterName;
    }

    [Serializable, NetSerializable]
    public sealed class DreamFilterOutline : DreamFilter {
        public float Size;
        public string? Color;
    }

    public class VerbSystem {
        [Serializable, NetSerializable]
        public enum VerbAccessibility { Usr, InUsr, View, InWorld }

        [Serializable, NetSerializable]
        public struct VerbArg {
            public string Name;
            public DreamValueType Types;
            public bool List;
        }

        [Serializable, NetSerializable]
        public struct VerbInfo {
            public string Name, Category;
            public bool HiddenAttribute, ShowInPopupAttribute;
            public VerbAccessibility Accessibility;
            public int Range;
            public VerbArg[] Arguments;
        }

        [Serializable, NetSerializable]
        public sealed class AllVerbsEvent : EntityEventArgs { public VerbInfo[] Verbs = []; }

        [Serializable, NetSerializable]
        public sealed class RegisterVerbEvent : EntityEventArgs {
            public int VerbId;
            public VerbInfo VerbInfo;
        }

        [Serializable, NetSerializable]
        public sealed class UpdateClientVerbsEvent : EntityEventArgs { public int[] VerbIds = []; }

        [Serializable, NetSerializable]
        public sealed class InvalidVerbArgumentEvent : EntityEventArgs { public string? Argument; }

        [Serializable, NetSerializable]
        public sealed class VerbChoicesEvent : EntityEventArgs { public string[] Names = []; }
    }
}

namespace OpenDreamShared.Rendering {
    using OpenDreamShared.Dream;

    [Serializable, NetSerializable]
    public struct AnimateCall {
        public uint Number;
        public uint? StartAppearanceId;
        public uint EndAppearanceId;
        public TimeSpan Duration, Delay;
        public int Easing, Loop;
        public byte Flags;
        public bool Chained;
    }

    [Serializable, NetSerializable]
    public sealed class ClientMobEvent : EntityEventArgs { public NetEntity Mob; }

    public class SharedDMISpriteComponent {
        [Serializable, NetSerializable]
        public sealed class DMISpriteComponentState : ComponentState {
            public uint? AppearanceId;
            public ScreenLocation? ScreenLocation;
            public AnimateCall[]? Animations;
        }
    }

    [Serializable, NetSerializable]
    public sealed class DreamMobSightComponentState : ComponentState {
        public int Sight;
        public sbyte SeeInvisibility;
    }

    public class SharedAppearanceSystem {
        [Serializable, NetSerializable]
        public sealed class NewAppearancesEvent : EntityEventArgs { public byte[] Data { get; set; } = []; }

        [Serializable, NetSerializable]
        public sealed class RemoveAppearancesEvent : EntityEventArgs { public uint[] Appearances = []; }

        [Serializable, NetSerializable]
        public sealed class AnimationEvent : EntityEventArgs {
            public NetEntity Entity;
            public uint? TurfId;
            public uint TargetAppearanceId;
            public TimeSpan Duration;
            public int Delay, Easing, Loop, Flags;
            public bool ChainAnim;
        }

        [Serializable, NetSerializable]
        public sealed class TurfAnimationEvent : EntityEventArgs {
            public ClientObjectReference Turf;
            public AnimateCall Call;
        }

        [Serializable, NetSerializable]
        public sealed class FlickEvent : EntityEventArgs {
            public ClientObjectReference ClientRef;
            public int IconId;
            public string? IconState;
        }
    }

    public class SharedScreenOverlaySystem {
        [Serializable, NetSerializable]
        public sealed class AddScreenObjectEvent : EntityEventArgs { public NetEntity ScreenObject; }

        [Serializable, NetSerializable]
        public sealed class RemoveScreenObjectEvent : EntityEventArgs { public NetEntity ScreenObject; }
    }

    public class SharedClientImagesSystem {
        [Serializable, NetSerializable]
        public sealed class AddClientImageEvent : EntityEventArgs {
            public Vector3 TurfCoords;
            public NetEntity AttachedEntity, ImageEntity;
        }

        [Serializable, NetSerializable]
        public sealed class RemoveClientImageEvent : EntityEventArgs { public NetEntity ImageEntity; }
    }
}

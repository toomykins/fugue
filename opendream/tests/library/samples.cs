// Writes samples.txt: what the serializer of a Robust server makes of OpenDreamShared.dll beside it, to compare robust/
// with. It is the engine's own code, called by reflection since most of it is internal. In this folder, with the names of
// types.cs, and Content.Server of an OpenDream server that was built with engine 299.2.2 as ENGINE:
//
//   dotnet $SDK/Roslyn/bincore/csc.dll -nologo -noconfig -nostdlib -nullable -nowarn:CS8600,CS8602,CS8603,CS8604 -out:$OUT/samples.dll \
//     $(printf -- '-r:%s ' $CORE/System.*.dll $CORE/netstandard.dll) -r:$ENGINE/Robust.Shared.dll \
//     -r:$ENGINE/Robust.Shared.Maths.dll -r:$ENGINE/SpaceWizards.NetSerializer.dll -r:OpenDreamShared.dll samples.cs
//   dotnet exec --runtimeconfig $ENGINE/OpenDreamServer.runtimeconfig.json $OUT/samples.dll $ENGINE OpenDreamShared.dll >samples.txt
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Numerics;
using System.Reflection;
using System.Runtime.Loader;
using NetSerializer;
using OpenDreamShared.Dream;
using OpenDreamShared.Rendering;
using Robust.Shared.Enums;
using Robust.Shared.GameObjects;
using Robust.Shared.GameStates;
using Robust.Shared.Log;
using Robust.Shared.Map;
using Robust.Shared.Map.Components;
using Robust.Shared.Maths;
using Robust.Shared.Serialization;
using Robust.Shared.Timing;

static class Samples {
    const BindingFlags Any = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic;

    static void Main(string[] args) {
        AssemblyLoadContext.Default.Resolving += (context, name) =>
            context.LoadFromAssemblyPath(name.Name == "OpenDreamShared" ? Path.GetFullPath(args[1]) : $"{args[0]}/{name.Name}.dll");
        Run();
    }

    static Type Find(string name) => typeof(GameState).Assembly.GetType(name, true);
    static object New(string name, params object?[] args) =>
        Activator.CreateInstance(Find(name), Any, null, args, null);

    static void Run() {
        var strings = System.Runtime.CompilerServices.RuntimeHelpers.GetUninitializedObject(Find("Robust.Shared.Serialization.RobustMappedStringSerializer"));
        var table = New("Robust.Shared.Serialization.RobustMappedStringSerializer+MappedStringDict", new LogManager().GetSawmill("szr"));
        strings.GetType().GetField("_dict", Any).SetValue(strings, table);
        table.GetType().GetMethod("AddString").Invoke(table, ["mapped"]);
        table.GetType().GetMethod("FinalizeMapping").Invoke(table, []);

        // RobustSerializer.Initialize
        Assembly[] all = [typeof(GameState).Assembly, typeof(Vector2i).Assembly, typeof(ClientMobEvent).Assembly];
        var types = all.SelectMany(a => a.DefinedTypes).Where(t => Attribute.IsDefined(t, typeof(NetSerializableAttribute), false))
            .Select(t => t.AsType()).OrderBy(t => t.FullName, StringComparer.InvariantCulture).ToList();
        types.Add(typeof(Vector2i));
        types.Add(typeof(Vector2));
        var custom = new List<ITypeSerializer> { (ITypeSerializer)strings };
        foreach (var name in new[] { "NetMathSerializer", "NetBitArraySerializer", "NetComponentDeltaStateSerializer",
                                     "NetFormattedStringSerializer", "NetUnsafeFloatSerializer" })
            custom.Add((ITypeSerializer)New("Robust.Shared.Serialization." + name));
        var serializer = new Serializer(types, new Settings { CustomTypeSerializers = custom.ToArray() });
        Console.WriteLine($"hash {serializer.GetSHA256()}");

        void Write(string name, object value) {
            var to = new MemoryStream();
            serializer.Serialize(to, value);
            Console.WriteLine($"{name} {Convert.ToHexString(to.ToArray())}");
        }
        Write("mob", new ClientMobEvent { Mob = new NetEntity(5) });
        Write("verb", new VerbSystem.RegisterVerbEvent {
            VerbId = 300,
            VerbInfo = new() {
                Name = "mapped", Category = "h\u00e9llo", ShowInPopupAttribute = true, Range = -1,
                Accessibility = VerbSystem.VerbAccessibility.View,
                Arguments = [new() { Name = "t", Types = DreamValueType.Text | DreamValueType.Null, List = true }]
            }
        });

        var now = new GameTick(7);
        ComponentChange Change(object state) => new(1, (IComponentState)state, now);
        EntityState Entity(int id, params object[] states) => new(new NetEntity(id), states.Select(Change).ToArray(), now);
        object Place(float x, float y, int parent) => New("Robust.Shared.GameObjects.TransformComponentState",
            new Vector2(x, y), new Angle(0), new NetEntity(parent), false, false);
        // Map 1 at level 1 with grid 2 of one chunk, two by two; an obj at 1,1, a mob in it, and the player's at 0,1
        var tiles = new[] { new Tile(11), new Tile(12), new Tile(13), new Tile(14) };
        var datum = typeof(MapGridComponent).Assembly.GetTypes().Single(t => t.Name == "ChunkDatum");
        var chunk = datum.GetMethod("CreateModified").Invoke(null, [tiles, new HashSet<string>(), new Box2i(0, 0, 2, 2)]);
        var chunks = (System.Collections.IDictionary)Activator.CreateInstance(typeof(Dictionary<,>).MakeGenericType(typeof(Vector2i), datum));
        chunks[new Vector2i(0, 0)] = chunk;
        var step = new AnimateCall {
            Number = 1, StartAppearanceId = 21, EndAppearanceId = 22, Duration = TimeSpan.FromMilliseconds(300),
            Delay = TimeSpan.FromMilliseconds(100), Easing = 1, Loop = -1
        };
        Write("full", new GameState(GameTick.Zero, now, 9, new[] {
            Entity(1, Place(0, 0, 0), new MapComponentState(new MapId(1), true, false, true)),
            Entity(2, Place(0, 0, 1), New("Robust.Shared.Map.Components.MapGridComponentState", (ushort)2, chunks, now)),
            Entity(3, Place(1, 1, 2), new SharedDMISpriteComponent.DMISpriteComponentState {
                AppearanceId = 21, Animations = [step],
                ScreenLocation = new() { X = 1, PixelOffsetY = 4, VerticalAnchor = VerticalAnchor.Center }
            }),
            Entity(4, Place(0, 0, 3), new DreamMobSightComponentState { Sight = 4 }),
            Entity(5, Place(0, 1, 2), new DreamMobSightComponentState { Sight = 16, SeeInvisibility = -3 })
        }, new[] { new SessionState { Name = "mapped", Status = SessionStatus.InGame, ControlledEntity = new NetEntity(3) } },
            new NetEntity[] { }));
        // The obj takes a step, and the mob in it is gone
        var moved = New("Robust.Shared.GameObjects.TransformComponentDeltaState");
        moved.GetType().GetField("LocalPosition").SetValue(moved, new Vector2(0, 1));
        moved.GetType().GetProperty("ChangedFields").SetValue(moved,
            1UL << (int)moved.GetType().GetField("LocalPosition").CustomAttributes.Select(a => a.ConstructorArguments.First().Value).OfType<int>().First());
        Write("delta", new GameState(now, new GameTick(8), 9, new[] { Entity(3, moved) }, Array.Empty<SessionState>(),
            new[] { new NetEntity(4) }));
    }
}

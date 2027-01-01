// The world odtest.cpp and probe.cpp play in, compiled by OpenDream's own compiler.
world
	name = "od world"
	maxx = 15
	maxy = 11
	maxz = 2
	view = 3
	turf = /turf/floor
	mob = /mob/player

turf
	icon = 'od.dmi'
	icon_state = "floor"
turf/floor
	name = "floor"
	Click(location, control, params)
		world << "TURF [x],[y] shift [params2list(params)["shift"]]"
turf/wall
	name = "wall"
	density = 1
	opacity = 1
turf/lava
	name = "lava"
	color = "#ff0000"

obj/crate
	name = "\improper crate"
	icon = 'od.dmi'
	icon_state = "player"
	layer = 3.5
	pixel_x = 5
	pixel_y = -3
	color = "#ff8000"
	alpha = 128
	dir = EAST
	Click(location, control, params)
		if(params2list(params)["middle"])
			world << "STAT [name] ctrl [params2list(params)["ctrl"]]"
			return
		world << "CLICK [src.type] icon [params2list(params)["icon-x"]]"
		if(x == 10)
			loc = locate(9, 6, 1)
			new /turf/lava(locate(6, 6, 1))
		else
			del(src)

obj/hud
	name = "hud"
	icon = 'od.dmi'
	icon_state = "player"
	color = "#00c0ff"
	screen_loc = "2:4,CENTER+1"
	Click(location, control, params)
		world << "HUD [params2list(params)["icon-x"]]"
		screen_loc = "3,1 to 4,1"

client/verb/whoami()
	set category = "OOC"
	src << "CLIENT [istype(src, /client)]"

obj/prop
	name = "prop"
	icon = 'od.dmi'
	icon_state = "player"

obj/filtered
	name = "filtered"
	icon = 'od.dmi'
	icon_state = "player"

// Where a server knows presses, DOWN, DRAG and UP come too.
obj/handle
	name = "handle"
	icon = 'od.dmi'
	icon_state = "player"
	proc/tell(what, over, params)
		world << "[what] [over] [params2list(params)["icon-x"]]"
	MouseDown(location, control, params)
		tell("DOWN", control, params)
	MouseUp(location, control, params)
		tell("UP", control, params)
	MouseDrag(over, a, b, c, control, params)
		tell("DRAG", over, params)
	MouseDrop(over, a, b, c, control, params)
		tell("DROP", over, params)
	var/clicks = 0
	Click(location, control, params)
		tell("CLICK [++clicks]", "", params)
	DblClick(location, control, params)
		tell("DOUBLE", "", params)
	MouseEntered(location, control, params)
		tell("ENTER", "", params)
	MouseExited(location, control, params)
		world << "EXIT"
	MouseMove(location, control, params)
		tell("MOVED", "", params)

client/MouseWheel(object, x, y, location, control, params)
	world << "WHEEL [object] [y]"

mob/stranger
	name = "a Stranger"
	icon = 'od.dmi'
	icon_state = "player"

obj/wallet
	name = "wallet"
	icon = 'od.dmi'
	icon_state = "crate"
	verb/fold()
		set src in usr
		world << "FOLD [usr.contents.len]"

obj/badge
	name = "badge"
	icon = 'od.dmi'
	icon_state = "badge"
	vis_flags = VIS_INHERIT_PLANE | VIS_INHERIT_ID

// Takes the player in, who then looks out of it, as an SS13 locker does
obj/closet
	name = "closet"
	icon = 'od.dmi'
	icon_state = "wall"
	verb/hatch()
		set src = usr.loc
		world << "HATCH [name]"

// What an AI looks through: a mob that is not the player's, with a sight of its own
mob/lens
	name = "lens"
	icon = 'od.dmi'
	icon_state = "hat"
	see_invisible = 5
	verb/blink()
		world << "BLINK"

client/verb/hurry()
	world.tick_lag = 0.33

// The way back is a verb of the client, which always has it
client/verb/home()
	mob.sight = 0
	mob.see_invisible = 0
	if(istype(mob.loc, /obj/closet))
		mob.loc = locate(8, 5, 1)
	eye = mob

// What becomes of the closet the player is in, and of the eye
client/verb/fate(what as text)
	var/obj/closet/C = mob.loc
	switch(what)
		if("moves")
			C.loc = get_step(C, WEST)
		if("other")
			C = new(locate(3, 9, 1))
			C.name = "wardrobe"
			mob.loc = C
			eye = C
		if("away")
			eye = locate(/obj/prop) in world
		if("deleted")
			del(eye)
		if("null")
			eye = null
	world << "FATE [what] [isnull(eye) ? "no eye" : eye.type]"

mob/player
	name = "player"
	icon = 'od.dmi'
	icon_state = "player"
	Login()
		client.eye = src // OpenDream leaves a returning player without one
		loc = locate(8, 6, 1)
		src << "hello <b>bridge</b>"
		client.screen += new /obj/hud
	Move()
		. = ..()
		world << "MOVE [x],[y]"

	Topic(href, href_list)
		world << "TOPIC [href_list["go"]] [href_list["text"]]"
	verb/shout(t as text)
		set category = "IC"
		world << "SHOUT [t]"
	verb/add(a as num, b as num)
		world << "SUM [a + b]"
	verb/poke(obj/O as obj in view())
		world << "POKE [O.type]"
	var/list/tongues = list("one tongue", "it's another")
	verb/speak(L as anything in tongues, mob/M as mob in view())
		world << "SPEAK [L] [M?.type]"
	verb/secret()
		set hidden = 1
		for(var/obj/hud/H in client.screen)
			client.screen -= H
	verb/restart(where as null|text)
		if(where)
			client << link(where)
			sleep(10)
		world.Reboot()
	verb/take()
		var/obj/wallet/W = locate() in src
		if(!W)
			new /obj/wallet(src)
		else if(!W.screen_loc)
			W.screen_loc = "2,1"
			client.screen += W
		else
			W.loc = loc
			client.screen -= W
	verb/enter(stay as num)
		var/obj/closet/C = locate() in world
		if(!C)
			C = new(locate(12, 9, 1))
		loc = C
		if(!stay)
			client.eye = C
	verb/watch(level as num)
		var/mob/lens/L = locate() in world
		if(!L)
			L = new
		L.loc = locate(4, 4, level)
		sight = SEE_TURFS
		see_invisible = 60
		client.eye = L
	verb/stack()
		var/obj/prop/first = locate("first")
		if(!first)
			for(var/each in list("first", "second"))
				var/obj/prop/P = new
				P.tag = P.name = each
				P.screen_loc = "1,1"
				client.screen += P
		else if(client.screen[1] == first)
			client.screen -= first
			client.screen += first
		else
			client.screen.Cut()
	verb/camera(what as text)
		if(!cam_screen)
			cam_screen = new
			walker = new(locate(5, 5, 2))
		var/list/turfs = list()
		switch(what)
			if("near")
				turfs = block(locate(6, 4, 1), locate(8, 6, 1))
			if("far", "look")
				turfs = block(locate(4, 4, 2), locate(6, 6, 2))
			if("change")
				walker.loc = locate(6, 5, 2)
				new /turf/wall(locate(4, 4, 2))
				var/turf/T = locate(6, 6, 2)
				T.vis_contents += kept[1]
				return
			if("leave")
				walker.loc = locate(12, 9, 2)
				return
			if("back")
				walker.loc = locate(4, 6, 2)
				return
			if("close")
				client.screen -= cam_screen
				return
		cam_screen.vis_contents = turfs
		if(what != "far")
			client.screen |= cam_screen
	verb/ask()
		world << "ALERT [alert(src, "Which one?", "Question", "Red", "Blue")]"
		world << "TEXT [input(src, "Your name?", "Name", "nobody") as text]"
		world << "NUM [1 + (input(src, "How many?", "Count", 5) as num)]"
		world << "PICK [input(src, "Which?", "Pick") as null|anything in list("one", "\proper two words", "three")]"
		var/none = input(src, "Cancel me", "Cancel") as null|text
		world << "NONE [isnull(none)]"
		var/file = input(src, "A file?", "File") as null|file
		world << "FILE [isnull(file) ? "none" : "[file] [length(file2text(file))]"]"
	verb/keep()
		src << ftp('pic.png', "kept pic.png")
		src << ftp("notes.txt")
	verb/page()
		src << browse_rsc('pic.png', "pic.png")
		src << browse("\[1,2]", "file=list.json&display=0")
		src << browse("<h2>" + "\improper Page</h2><img src='pic.png'><a href='byond://?src=\ref[src];go=1;text=a%20b'>link</a>", "window=page;size=320x240")
		src << output("a&b", "page.browser:fill")
		winset(src, "page", "title=Hello")
		src << link("https://example.com/")
	verb/repage()
		src << browse("again", "window=page")
	verb/noise()
		var/sound/loop = sound('beep.wav', channel = 5, volume = 20)
		loop.repeat = 1
		src << loop
		src << sound('beep.wav', channel = 700, volume = 50)
		sleep(5)
		for(var/sound/S in client.SoundQuery())
			world << "PLAYING [S.len > 0]"
		src << sound(null, channel = 5)
	var/count = 0
	verb/count()
		count++
	verb/things()
		client.statpanel = "Things"
	Stat()
		if(statpanel("Status"))
			stat("Count", count)
			if(count == 1)
				stat("", "between")
				stat("", "between")
			stat("Place", "[x],[y]")
		if(statpanel("Things"))
			for(var/obj/crate/C in world)
				stat("Thing", C)
			stat("last", "row")
	var/list/pictures
	verb/show()
		var/obj/prop/P = locate() in world
		animate(P, pixel_x = 16, alpha = 100, time = 3, loop = -1, easing = SINE_EASING)
		animate(transform = matrix() * 2, time = 4)
		animate(src, pixel_y = 8, time = 2)
		var/turf/T = locate(5, 5, 1)
		animate(T, color = "#00ff00", time = 5)
		flick("hat", P)
		flick('od.dmi', src)
		flick("wall", T)
		var/image/I = image('od.dmi', P, "wall", pixel_x = 3)
		I.override = 1
		pictures = list(I, image('od.dmi', src, "cross"), image('od.dmi', locate(6, 4, 1), "cross"))
		for(var/image/each in pictures)
			client.images += each
	verb/hide()
		client.images.Cut()
		pictures = null
		var/obj/prop/P = locate() in world
		P.vis_contents.Cut()
		animate(P)
	verb/query()
		world << "GET [winget(src, "page", "size")]"
		world << "EXISTS [winexists(src, "page")]"

// A console as SS13 has it: its picture is in a map control of its own, and shows the turfs that a camera sees
obj/cam_screen
	name = "camera"
	screen_loc = "camera_console_\[0x1]_map:1,1"
obj/walker
	name = "walker"
	icon = 'od.dmi'
	icon_state = "player"
var/obj/cam_screen/cam_screen
var/obj/walker/walker

// OpenDream deletes what only a vis_contents or client.images refers to
var/list/kept

world/New()
	..()
	var/obj/crate/C = new(locate(10, 6, 1))
	C.overlays += "hat"
	new /turf/wall(locate(7, 7, 1))
	new /turf/lava(locate(5, 4, 2))
	var/obj/hidden = new /obj/crate(locate(8, 8, 1))
	hidden.name = "hidden"
	hidden.invisibility = 50
	var/obj/prop/P = new(locate(7, 4, 1))
	var/obj/handle/H = new(locate(10, 4, 1))
	H.color = "#0000ff" // OpenDream says which mouse procs an obj has once its look was changed
	new /mob/stranger(locate(9, 8, 1))
	var/obj/badge/B = new
	var/obj/badge/inner = new
	inner.name = "inner"
	inner.pixel_x = -12
	kept = list(B, inner)
	var/obj/filtered = new /obj/filtered(locate(7, 5, 1))
	filtered.filters += filter(type="outline", size=2, color="#ff000080")
	filtered.filters += filter(type="alpha", x=3, render_source="*mask", flags=MASK_INVERSE)
	filtered.filters += filter(type="ripple", x=1, y=-2, size=3, repeat=4, radius=5, falloff=0.5)
	filtered.filters += filter(type="bloom", threshold="#102030", size=2, offset=1, alpha=200)
	filtered.filters += filter(type="outline", size=1, color="#00ff00")
	filtered.filters += filter(type="alpha", icon='od.dmi')
	filtered.filters += filter(type="color", color=list(0,1,0, 1,0,0, 0,0,1))
	B.vis_contents += inner
	P.vis_contents += B
	var/turf/T = locate(6, 5, 1)
	T.vis_contents += B

package org.wwhdrecomp.app;

import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;

/**
 * Game controllers and hardware keyboards, read as a Wii U GamePad. Controllers map by button
 * position by default (the bottom face button is the Wii U's B, as on macOS), and the user can
 * assign every Wii U button to another controller button (Controls › Controller buttons), and so Jump
 * anywhere's and the moon jump's own inputs (L1 by default, with the Wii U's L); the
 * keyboard layout matches the macOS build: WASD move, arrows camera, K/Space = A, J = B, L = X,
 * I = Y, Q/E = L/R, Left Shift = ZL, C = ZR, Enter = +, Tab = -, H = Home, 1-4 = D-pad, X/V =
 * stick clicks.
 */
final class InputMapper {
    int padButtons, keyButtons;

    // ---- controller button assignment: for each Wii U button, the Android key code of the
    // controller button that presses it (analog triggers count as L2 / R2, a hat D-pad as the D-pad; 0: none,
    // an item button taken off for a jump), then the same for our own inputs (OWN_JUMP, OWN_MOON)
    static final int[] WIIU = {Native.A, Native.B, Native.X, Native.Y, Native.L, Native.R, Native.ZL, Native.ZR,
            Native.MINUS, Native.PLUS, Native.STICK_L, Native.STICK_R, Native.UP, Native.DOWN, Native.LEFT, Native.RIGHT,
            Native.JUMP, Native.MOON};
    static final int OWN_JUMP = 16, OWN_MOON = 17, WIIU_COUNT = 16;
    static final int[] DEFAULT_MAP = {KeyEvent.KEYCODE_BUTTON_B, KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_Y,
            KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_L1, KeyEvent.KEYCODE_BUTTON_R1, KeyEvent.KEYCODE_BUTTON_L2,
            KeyEvent.KEYCODE_BUTTON_R2, KeyEvent.KEYCODE_BUTTON_SELECT, KeyEvent.KEYCODE_BUTTON_START,
            KeyEvent.KEYCODE_BUTTON_THUMBL, KeyEvent.KEYCODE_BUTTON_THUMBR, KeyEvent.KEYCODE_DPAD_UP,
            KeyEvent.KEYCODE_DPAD_DOWN, KeyEvent.KEYCODE_DPAD_LEFT, KeyEvent.KEYCODE_DPAD_RIGHT,
            KeyEvent.KEYCODE_BUTTON_L1, KeyEvent.KEYCODE_BUTTON_L1};
    final int[] map = DEFAULT_MAP.clone();
    // the controller's printed letters (ControllerSetup asks for them, pad_letters@<descriptor>): the key codes of the
    // buttons printed A, B, X, Y; null: not known (the names then by position, as on the Wii U). Some controllers
    // print Xbox's letters (A at the bottom), some Nintendo's (A on the right), some let the buttons be swapped
    // (issue #67): only the player knows
    int[] printed;
    static final String[] PRINTED_LETTERS = {"A", "B", "X", "Y"};
    static final int[] FACE_CODES = {KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B, KeyEvent.KEYCODE_BUTTON_X,
            KeyEvent.KEYCODE_BUTTON_Y};
    // by position (the Wii U's places): the codes for the Wii U's A (right), B (bottom), X (top), Y (left)
    static final int[] POSITION_CODES = {KeyEvent.KEYCODE_BUTTON_B, KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_Y,
            KeyEvent.KEYCODE_BUTTON_X};

    /** the stored printed letters ("" or anything unreadable: not known) */
    void loadPrinted(String s) {
        printed = parsePrinted(s);
    }

    static int[] parsePrinted(String s) {
        String[] f = s == null || s.isEmpty() ? new String[0] : s.split(",");
        if (f.length != 4) return null;
        int[] p = new int[4];
        try {
            for (int i = 0; i < 4; i++) p[i] = Integer.parseInt(f[i].trim());
        } catch (NumberFormatException e) {
            return null;
        }
        return p;
    }

    static String printedString(int[] p) {
        if (p == null) return "";
        return p[0] + "," + p[1] + "," + p[2] + "," + p[3];
    }

    /** the letter printed on controller button `code` (null: not known, or not a lettered face button) */
    String printedLetter(int code) {
        if (printed != null)
            for (int i = 0; i < 4; i++)
                if (printed[i] == code) return PRINTED_LETTERS[i];
        return null;
    }

    // where the printed letters sit (ControllerSetup asks after each letter, pad_places@<descriptor>): the place of the
    // buttons printed A, B, X, Y; null: not known (Android's own: its A south, B east, X west, Y north)
    int[] places;
    static final int SOUTH = 0, EAST = 1, NORTH = 2, WEST = 3;
    // the Wii U's place of its A, B, X, Y
    static final int[] WIIU_PLACES = {EAST, SOUTH, NORTH, WEST};
    // Android's: KEYCODE_BUTTON_A, B, X, Y (FACE_CODES)
    static final int[] ANDROID_PLACES = {SOUTH, EAST, WEST, NORTH};

    void loadPlaces(String s) {
        places = parsePrinted(s);
        if (places == null) return;
        boolean[] seen = new boolean[4];
        for (int p : places) {
            if (p < 0 || p > 3 || seen[p]) { places = null; return; }
            seen[p] = true;
        }
    }

    /** the place of face button `code` (SOUTH..WEST), -1: not a face button */
    int placeOf(int code) {
        if (printed != null && places != null)
            for (int i = 0; i < 4; i++)
                if (printed[i] == code) return places[i];
        for (int i = 0; i < 4; i++)
            if (FACE_CODES[i] == code) return ANDROID_PLACES[i];
        return -1;
    }

    /** the face button at a place */
    int codeAt(int place) {
        for (int c : FACE_CODES)
            if (placeOf(c) == place) return c;
        return 0;
    }

    /** by position: the codes of the buttons at the Wii U's places of its A, B, X, Y */
    int[] positionCodes() {
        int[] p = new int[4];
        for (int i = 0; i < 4; i++) p[i] = codeAt(WIIU_PLACES[i]);
        return p;
    }

    /** the printed letters are where the Wii U has them (by letters and by position are one) */
    static boolean printedAsWiiU(int[] p, int[] places) {
        if (p == null) return false;
        return places != null ? java.util.Arrays.equals(places, WIIU_PLACES) : java.util.Arrays.equals(p, POSITION_CODES);
    }

    /** the game's button picture (its HUD's A, B, X, Y in their Wii U places): for each of the Wii U's A, B, X, Y,
     *  the Wii U place its picture is drawn at, so that it sits where the controller button pressing it is. One
     *  on no face button keeps its place if free, else takes one left free */
    int[] hudPlaces() {
        int[] out = {-1, -1, -1, -1};
        boolean[] taken = new boolean[4];
        for (int i = 0; i < 4; i++) {
            int place = placeOf(map[i]);
            if (place < 0 || taken[place]) continue;
            out[i] = place;
            taken[place] = true;
        }
        for (int i = 0; i < 4; i++) {
            if (out[i] >= 0) continue;
            int place = WIIU_PLACES[i];
            if (taken[place]) for (place = 0; taken[place]; place++) ;
            out[i] = place;
            taken[place] = true;
        }
        // as the Wii U's buttons: the picture of Wii U button i goes to the spot of the Wii U button at that place
        int[] spot = new int[4];
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++)
                if (WIIU_PLACES[j] == out[i]) spot[i] = j;
        return spot;
    }
    static final int JOYCON_VENDOR = 0x057E;
    static final int JOYCON_LEFT_PRODUCT = 0x2006;
    static final int JOYCON_RIGHT_PRODUCT = 0x2007;

    static final class DeviceState {
        final java.util.Set<Integer> pressed = new java.util.HashSet<>();
        final java.util.Set<Integer> hatPressed = new java.util.HashSet<>();
        boolean analogL2, analogR2;
        float lx, ly, rx, ry, hatX, hatY;
    }

    private final java.util.Map<Integer, DeviceState> devices = new java.util.HashMap<>();  // per-device held state
    private final float[] tmpStick = new float[2];  // scratch buffer to avoid allocations in onMotion
    private volatile boolean pairedJoyCons;  // true when both Joy-Con (L) and (R) are connected
    private int pulse;  // Wii U buttons held for a moment by the activity (a short press of Select)

    private DeviceState stateOf(int devId) {
        DeviceState st = devices.get(devId);
        if (st == null) {
            st = new DeviceState();
            devices.put(devId, st);
        }
        return st;
    }

    static boolean isJoyConLeft(InputDevice d) {
        return d != null && d.getVendorId() == JOYCON_VENDOR && d.getProductId() == JOYCON_LEFT_PRODUCT;
    }

    static boolean isJoyConRight(InputDevice d) {
        return d != null && d.getVendorId() == JOYCON_VENDOR && d.getProductId() == JOYCON_RIGHT_PRODUCT;
    }

    static boolean isJoyCon(InputDevice d) { return isJoyConLeft(d) || isJoyConRight(d); }

    static boolean isIgnoredPairedSideKey(boolean paired, boolean isLeft, boolean isRight, int code) {
        if (!paired) return false;
        if (isLeft) return code == KeyEvent.KEYCODE_BUTTON_R1 || code == KeyEvent.KEYCODE_BUTTON_R2;
        if (isRight) return code == KeyEvent.KEYCODE_BUTTON_L1 || code == KeyEvent.KEYCODE_BUTTON_L2;
        return false;
    }

    boolean isPairedJoyCons() { return pairedJoyCons; }

    void refreshPairedJoyCons() {
        boolean hasL = false, hasR = false;
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice d = InputDevice.getDevice(id);
            if (isJoyConLeft(d)) hasL = true;
            else if (isJoyConRight(d)) hasR = true;
            if (hasL && hasR) break;
        }
        pairedJoyCons = hasL && hasR;
    }

    void onDeviceRemoved(int deviceId) {
        if (devices.remove(deviceId) != null) recompute();
    }

    /** the stored assignment ("" or anything unreadable: the default; one from before our own inputs: they on L1) */
    void loadMap(String s) {
        System.arraycopy(DEFAULT_MAP, 0, map, 0, map.length);
        String[] f = s == null ? new String[0] : s.split(",");
        if (f.length == map.length || f.length == WIIU_COUNT) {
            try {
                for (int i = 0; i < f.length; i++) map[i] = Integer.parseInt(f[i].trim());
            } catch (NumberFormatException e) {
                System.arraycopy(DEFAULT_MAP, 0, map, 0, map.length);
            }
        }
        recompute();  // (buttons held meanwhile: by the new map)
    }

    String mapString() {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < map.length; i++) b.append(i == 0 ? "" : ",").append(map[i]);
        return b.toString();
    }

    boolean isDefaultMap() { return java.util.Arrays.equals(map, DEFAULT_MAP); }

    /** Wii U button i goes to controller button `code`; the button that had it gets i's old one (i had none: a free
     *  one, else none) */
    void assign(int i, int code) {
        int old = map[i] != 0 ? map[i] : freeButton(code);
        for (int j = 0; j < map.length; j++)
            if (j != i && map[j] == code) map[j] = old;
        map[i] = code;
        recompute();
    }

    static boolean own(int i) { return i >= WIIU_COUNT; }

    /** a Wii U button the game doesn't read in play (L, checked 2026-10-08; d-pad down, by the user 2026-10-22): it
     *  may share a button with a jump */
    private static boolean freeInPlay(int i) { return WIIU[i] == Native.L || WIIU[i] == Native.DOWN; }

    /** the Wii U buttons (indices) on controller button `code` that our own input there would clash with */
    java.util.List<Integer> clashes(int code) {
        java.util.List<Integer> l = new java.util.ArrayList<>();
        for (int j = 0; j < WIIU_COUNT; j++)
            if (map[j] == code && !freeInPlay(j)) l.add(j);
        return l;
    }

    /** where clashes(code) move when our input i goes to `code`: i's old button, unless the other one of ours stays
     *  there, else a button with nothing on it in play; 0: none free */
    int moveTarget(int i, int code) {
        int old = map[i], other = i == OWN_JUMP ? OWN_MOON : OWN_JUMP;
        if (old != 0 && old != code && map[other] != old) return old;
        return freeButton(code);
    }

    /** a controller button (of the default ones) with neither our inputs nor a Wii U button used in play, but `except`; 0 */
    private int freeButton(int except) {
        for (int c : DEFAULT_MAP) {
            if (c == except) continue;
            boolean free = true;
            for (int j = 0; j < map.length && free; j++)
                if (map[j] == c && (own(j) || !freeInPlay(j))) free = false;
            if (free) return c;
        }
        return 0;
    }

    /** our input i (OWN_JUMP / OWN_MOON) goes to controller button `code`: the Wii U buttons there in play move to
     *  moveTarget (its free ones come over), or with `remove` press nothing any more */
    void assignOwn(int i, int code, boolean remove) {
        java.util.List<Integer> moving = clashes(code);
        int target = remove || moving.isEmpty() ? 0 : moveTarget(i, code);
        if (target != 0)
            for (int j = 0; j < WIIU_COUNT; j++)
                if (map[j] == target) map[j] = code;
        for (int j : moving) map[j] = target;
        map[i] = code;
        recompute();
    }

    // ---- L1 and d-pad down as an extra item button (Controller buttons page, the clash dialog, the setup's "to L"):
    // the item button X / Y / R moves onto it; L1 then no longer presses the Wii U's L (no page turns in the item
    // screen, no mic button for the songs), d-pad down stays d-pad down outside play (MainActivity.pushInput)
    static final int[] ITEM_INDEX = {2, 3, 5};  // X, Y, R in WIIU
    static final int[] EXTRA_ITEM_CODES = {KeyEvent.KEYCODE_BUTTON_L1, KeyEvent.KEYCODE_DPAD_DOWN};

    static boolean extraItemCode(int code) { return code == KeyEvent.KEYCODE_BUTTON_L1 || code == KeyEvent.KEYCODE_DPAD_DOWN; }

    /** the item button (WIIU index) on controller button `code`; -1: none */
    int itemOn(int code) {
        for (int j : ITEM_INDEX)
            if (map[j] == code) return j;
        return -1;
    }

    /** item button `item` (WIIU index; -1: none) on L1 / d-pad down `code`. The item leaves its button; our inputs on
     *  `code` go there (a swap), or with none to the other one of ours, else none. The item that was on `code` goes
     *  back to its own default button if that one has nothing for play, else it is taken off. L1 with an item drops
     *  the Wii U's L; without one it has it back (where nothing else has it) */
    void setExtraItem(int code, int item) {
        int prev = itemOn(code);
        if (prev == item) return;
        if (prev >= 0) {
            int home = DEFAULT_MAP[prev];
            map[prev] = home != code && !busyInPlay(home) ? home : 0;
        }
        if (item >= 0) {
            int old = map[item];
            map[item] = code;
            for (int j = OWN_JUMP; j <= OWN_MOON; j++) {
                if (map[j] != code) continue;
                int other = map[j == OWN_JUMP ? OWN_MOON : OWN_JUMP];
                map[j] = old != 0 ? old : other != code ? other : 0;
            }
            if (code == KeyEvent.KEYCODE_BUTTON_L1)
                for (int j = 0; j < WIIU_COUNT; j++)
                    if (WIIU[j] == Native.L && map[j] == code) map[j] = 0;
        } else if (code == KeyEvent.KEYCODE_BUTTON_L1) {
            for (int j = 0; j < WIIU_COUNT; j++)
                if (WIIU[j] == Native.L && map[j] == 0) map[j] = code;
        }
        recompute();
    }

    /** controller button `code` has one of our inputs or a Wii U button the game reads in play */
    private boolean busyInPlay(int code) {
        for (int j = 0; j < map.length; j++)
            if (map[j] == code && (own(j) || !freeInPlay(j))) return true;
        return false;
    }

    /** our input i goes to `code`, and the item buttons there in play to L1 / d-pad down `to` (setExtraItem): the
     *  first one, the others are taken off */
    void assignOwnMovingItem(int i, int code, int to) {
        java.util.List<Integer> moving = clashes(code);
        assignOwn(i, code, true);
        if (!moving.isEmpty()) setExtraItem(to, moving.get(0));
    }

    /** the item buttons (bits) held only through d-pad down: outside play it is d-pad down only */
    int downItemBits() {
        boolean downHeld = false;
        for (DeviceState st : devices.values()) {
            if (st.pressed.contains(KeyEvent.KEYCODE_DPAD_DOWN) || st.hatPressed.contains(KeyEvent.KEYCODE_DPAD_DOWN)) {
                downHeld = true;
                break;
            }
        }
        if (!downHeld) return 0;
        int bits = bitFor(KeyEvent.KEYCODE_DPAD_DOWN) & (Native.X | Native.Y | Native.R);
        for (DeviceState st : devices.values()) {
            for (int code : st.pressed)
                if (code != KeyEvent.KEYCODE_DPAD_DOWN) bits &= ~bitFor(code);
            for (int code : st.hatPressed)
                if (code != KeyEvent.KEYCODE_DPAD_DOWN) bits &= ~bitFor(code);
            if (st.analogL2) bits &= ~bitFor(KeyEvent.KEYCODE_BUTTON_L2);
            if (st.analogR2) bits &= ~bitFor(KeyEvent.KEYCODE_BUTTON_R2);
        }
        return bits;
    }

    // ---- the setup's presets (ControllerSetup): from the default map, the face buttons by position (as on the Wii U:
    // the bottom one is B) or by their printed letters (A is A); then Jump anywhere and the moon jump on L1 (Original), or
    // both on controller button `jump`, whose Wii U buttons in play go to L1 with the Wii U's L coming over (moveToL;
    // an item button: L1 becomes that item button, setExtraItem), or are taken off (only X / Y / R, with the item ring
    // d-pad up / left / right: removableOnly)
    static final int PRESET_ORIGINAL = 0, PRESET_TAKE_OFF = 1, PRESET_MOVE_TO_L = 2;

    void preset(boolean letters, int preset, int jump) {
        System.arraycopy(DEFAULT_MAP, 0, map, 0, map.length);
        // (by position: where the setup was told the buttons sit, else Android's places)
        System.arraycopy(letters ? (printed != null ? printed : FACE_CODES) : positionCodes(), 0, map, 0, 4);
        if (preset != PRESET_ORIGINAL && jump != 0 && jump != KeyEvent.KEYCODE_BUTTON_L1) {
            java.util.List<Integer> moving = clashes(jump);
            if (preset == PRESET_MOVE_TO_L && itemsOnly(moving)) {  // an item button: L1 becomes that item button
                map[OWN_JUMP] = map[OWN_MOON] = jump;
                for (int j : moving) map[j] = 0;
                setExtraItem(KeyEvent.KEYCODE_BUTTON_L1, moving.get(0));
                return;
            }
            if (preset == PRESET_MOVE_TO_L && !moving.isEmpty())  // (a button free in play, d-pad down: nothing moves)
                for (int j = 0; j < WIIU_COUNT; j++)
                    if (map[j] == KeyEvent.KEYCODE_BUTTON_L1) map[j] = jump;
            for (int j : moving) map[j] = preset == PRESET_MOVE_TO_L ? KeyEvent.KEYCODE_BUTTON_L1 : 0;
            map[OWN_JUMP] = map[OWN_MOON] = jump;
        }
        recompute();
    }

    /** the Wii U buttons (indices) are all item buttons X / Y / R, and there is one */
    static boolean itemsOnly(java.util.List<Integer> l) {
        for (int j : l)
            if (!removable(j, false)) return false;
        return !l.isEmpty();
    }

    /** the Wii U buttons on controller button `code` can all be taken off (removable) and there is one */
    boolean removableOnly(int code, boolean ring) {
        java.util.List<Integer> l = clashes(code);
        for (int j : l)
            if (!removable(j, ring)) return false;
        return !l.isEmpty();
    }

    /** Wii U button i may lose its controller button: an item button (its item: the other two stay), or with the item
     *  ring on (ItemRing.enabled) d-pad up / left / right, whose Wind Waker, cannon and salvage arm the ring has */
    static boolean removable(int i, boolean ring) {
        int b = i < WIIU_COUNT ? WIIU[i] : 0;
        return b == Native.X || b == Native.Y || b == Native.R || ring && ringCovers(i);
    }

    static boolean ringCovers(int i) { return i < WIIU_COUNT && (WIIU[i] == Native.UP || WIIU[i] == Native.LEFT || WIIU[i] == Native.RIGHT); }

    /** the d-pad directions taken off that only the item ring stands in for */
    java.util.List<Integer> ringTakenOff() {
        java.util.List<Integer> l = new java.util.ArrayList<>();
        for (int j = 0; j < WIIU_COUNT; j++)
            if (ringCovers(j) && map[j] == 0) l.add(j);
        return l;
    }

    /** the face buttons go by their letters (A presses the Wii U's A), not by position */
    boolean byLetters() {
        int[] l = printed != null ? printed : FACE_CODES;
        return map[0] == l[0] && map[1] == l[1];
    }

    /** the app's menus and dialogs: the controller button that selects (the Wii U's A: the right face button, or
     *  the A button with the Wii U's A on it, by letters; issue #61), and the one that goes back */
    static int menuSelect() {
        MainActivity a = MainActivity.instance;
        return a != null && a.inputMapper().map[0] == KeyEvent.KEYCODE_BUTTON_A ? KeyEvent.KEYCODE_BUTTON_A : KeyEvent.KEYCODE_BUTTON_B;
    }

    /** A controller's A / B on a plain Android page (the start page, the screen / GamePad search) as the app's menus
     *  take them: Android clicks with A and goes back with B, the menus go by the controller's map (by position the
     *  right button selects; a Wii U player pressed B to choose and left the app). The select button becomes the
     *  d-pad's centre (clicks the focused view), the back one Back if `back`, else nothing (null); other keys: e */
    static KeyEvent pageKey(android.content.SharedPreferences p, KeyEvent e, boolean back) {
        int code = e.getKeyCode();
        if (code != KeyEvent.KEYCODE_BUTTON_A && code != KeyEvent.KEYCODE_BUTTON_B) return e;
        InputDevice d = e.getDevice();
        InputMapper m = new InputMapper();
        m.loadMap(d != null ? p.getString("pad_map@" + d.getDescriptor(), p.getString("pad_map", "")) : p.getString("pad_map", ""));
        int select = m.map[0] == KeyEvent.KEYCODE_BUTTON_A ? KeyEvent.KEYCODE_BUTTON_A : KeyEvent.KEYCODE_BUTTON_B;
        if (code != select && !back) return null;
        return new KeyEvent(e.getDownTime(), e.getEventTime(), e.getAction(), code == select ? KeyEvent.KEYCODE_DPAD_CENTER : KeyEvent.KEYCODE_BACK,
                e.getRepeatCount(), e.getMetaState(), e.getDeviceId(), e.getScanCode(), e.getFlags(), e.getSource());
    }

    static int menuBack() { return menuSelect() == KeyEvent.KEYCODE_BUTTON_A ? KeyEvent.KEYCODE_BUTTON_B : KeyEvent.KEYCODE_BUTTON_A; }

    /** a PlayStation controller (Sony's vendor id, or its name): its face buttons have symbols, not letters */
    static boolean isSony(InputDevice d) {
        if (d == null) return false;
        String n = d.getName() == null ? "" : d.getName().toLowerCase(java.util.Locale.ROOT);
        return d.getVendorId() == 0x054C || n.contains("dualsense") || n.contains("dualshock") || n.contains("playstation");
    }

    /** a Nintendo controller: Android reads it by position, where its letters are the Wii U's */
    static boolean isNintendo(InputDevice d) { return d != null && d.getVendorId() == 0x057E; }

    /** the Wii U buttons the controller button presses */
    int bitFor(int code) {
        if (code == KeyEvent.KEYCODE_BACK) code = KeyEvent.KEYCODE_BUTTON_SELECT;  // some controllers send BACK for View
        if (code == 0) return 0;  // (0 in the map: none)
        int bits = 0;
        for (int i = 0; i < map.length; i++)
            if (map[i] == code) bits |= WIIU[i];
        return bits;
    }

    void pulse(int bits, boolean on) {
        pulse = on ? (pulse | bits) : (pulse & ~bits);
        recompute();
    }

    /** the buttons the activity holds for a moment (pulse), without the controller's */
    int pulseButtons() { return pulse; }

    void applyDeviceKey(int devId, int code, boolean down) {
        DeviceState st = stateOf(devId);
        if (down) st.pressed.add(code);
        else st.pressed.remove(code);
        recompute();
    }

    void recompute() {
        int b = pulse;
        float bestLX = 0f, bestLY = 0f, bestL2 = 0f;
        float bestRX = 0f, bestRY = 0f, bestR2 = 0f;
        for (DeviceState st : devices.values()) {
            for (int code : st.pressed) b |= bitFor(code);
            for (int code : st.hatPressed) b |= bitFor(code);
            if (st.analogL2) b |= bitFor(KeyEvent.KEYCODE_BUTTON_L2);
            if (st.analogR2) b |= bitFor(KeyEvent.KEYCODE_BUTTON_R2);
            float lm = st.lx * st.lx + st.ly * st.ly;
            if (lm > bestL2) { bestL2 = lm; bestLX = st.lx; bestLY = st.ly; }
            float rm = st.rx * st.rx + st.ry * st.ry;
            if (rm > bestR2) { bestR2 = rm; bestRX = st.rx; bestRY = st.ry; }
        }
        padButtons = b;
        lx = bestLX;
        ly = bestLY;
        rx = bestRX;
        ry = bestRY;
    }

    /** a controller button a user can assign (not Home / Guide, which opens the menu) */
    static boolean assignable(int code) {
        return code != KeyEvent.KEYCODE_BUTTON_MODE && code != KeyEvent.KEYCODE_HOME
                && (KeyEvent.isGamepadButton(code) || code == KeyEvent.KEYCODE_BACK || code == KeyEvent.KEYCODE_DPAD_UP
                        || code == KeyEvent.KEYCODE_DPAD_DOWN || code == KeyEvent.KEYCODE_DPAD_LEFT || code == KeyEvent.KEYCODE_DPAD_RIGHT);
    }

    /** the controller buttons an analog event holds down right now: triggers as L2 / R2, a hat as the D-pad */
    static java.util.List<Integer> analogButtons(MotionEvent e) {
        java.util.List<Integer> l = new java.util.ArrayList<>();
        InputDevice dev = e.getDevice();
        if (Math.max(triggerAxis(e, dev, MotionEvent.AXIS_LTRIGGER), triggerAxis(e, dev, MotionEvent.AXIS_BRAKE)) > 0.35f)
            l.add(KeyEvent.KEYCODE_BUTTON_L2);
        if (Math.max(triggerAxis(e, dev, MotionEvent.AXIS_RTRIGGER), triggerAxis(e, dev, MotionEvent.AXIS_GAS)) > 0.35f)
            l.add(KeyEvent.KEYCODE_BUTTON_R2);
        float hx = e.getAxisValue(MotionEvent.AXIS_HAT_X), hy = e.getAxisValue(MotionEvent.AXIS_HAT_Y);
        if (hx < -0.5f) l.add(KeyEvent.KEYCODE_DPAD_LEFT);
        if (hx > 0.5f) l.add(KeyEvent.KEYCODE_DPAD_RIGHT);
        if (hy < -0.5f) l.add(KeyEvent.KEYCODE_DPAD_UP);
        if (hy > 0.5f) l.add(KeyEvent.KEYCODE_DPAD_DOWN);
        return l;
    }

    /** a short name for the game's button letters (its font: ASCII): a face button's printed letter if known, else
     *  by position as on the Wii U; null: none */
    String labelOf(int code) {
        String l = printedLetter(code);
        return l != null ? l : shortName(code);
    }

    /** a short name for the game's button letters (its font: ASCII), the face buttons by position as on the Wii U;
     *  null: none */
    static String shortName(int code) {
        switch (code) {
            case KeyEvent.KEYCODE_BUTTON_A: return "B";
            case KeyEvent.KEYCODE_BUTTON_B: return "A";
            case KeyEvent.KEYCODE_BUTTON_X: return "Y";
            case KeyEvent.KEYCODE_BUTTON_Y: return "X";
            case KeyEvent.KEYCODE_BUTTON_L1: return "L";
            case KeyEvent.KEYCODE_BUTTON_R1: return "R";
            case KeyEvent.KEYCODE_BUTTON_L2: return "ZL";
            case KeyEvent.KEYCODE_BUTTON_R2: return "ZR";
            case KeyEvent.KEYCODE_BUTTON_SELECT: case KeyEvent.KEYCODE_BACK: return "-";
            case KeyEvent.KEYCODE_BUTTON_START: return "+";
            case KeyEvent.KEYCODE_BUTTON_THUMBL: return "L3";
            case KeyEvent.KEYCODE_BUTTON_THUMBR: return "R3";
            case KeyEvent.KEYCODE_DPAD_UP: return "^";
            case KeyEvent.KEYCODE_DPAD_DOWN: return "v";
            case KeyEvent.KEYCODE_DPAD_LEFT: return "<";
            case KeyEvent.KEYCODE_DPAD_RIGHT: return ">";
            case 0: return null;
            default: return "?";
        }
    }

    /** a controller button's name, by position for the face buttons (their letters differ by brand) */
    static String buttonName(int code) {
        switch (code) {
            case 0: return "—";
            case KeyEvent.KEYCODE_BUTTON_A: return "Bottom face button (A / Cross)";
            case KeyEvent.KEYCODE_BUTTON_B: return "Right face button (B / Circle)";
            case KeyEvent.KEYCODE_BUTTON_X: return "Left face button (X / Square)";
            case KeyEvent.KEYCODE_BUTTON_Y: return "Top face button (Y / Triangle)";
            case KeyEvent.KEYCODE_BUTTON_L1: return "L1 / LB";
            case KeyEvent.KEYCODE_BUTTON_R1: return "R1 / RB";
            case KeyEvent.KEYCODE_BUTTON_L2: return "L2 / LT";
            case KeyEvent.KEYCODE_BUTTON_R2: return "R2 / RT";
            case KeyEvent.KEYCODE_BUTTON_SELECT: case KeyEvent.KEYCODE_BACK: return "Select / View / Share";
            case KeyEvent.KEYCODE_BUTTON_START: return "Start / Menu / Options";
            case KeyEvent.KEYCODE_BUTTON_THUMBL: return "Left stick click";
            case KeyEvent.KEYCODE_BUTTON_THUMBR: return "Right stick click";
            case KeyEvent.KEYCODE_DPAD_UP: return "D-pad up";
            case KeyEvent.KEYCODE_DPAD_DOWN: return "D-pad down";
            case KeyEvent.KEYCODE_DPAD_LEFT: return "D-pad left";
            case KeyEvent.KEYCODE_DPAD_RIGHT: return "D-pad right";
            default: return KeyEvent.keyCodeToString(code).replace("KEYCODE_", "").replace('_', ' ');
        }
    }
    float lx, ly, rx, ry;          // aggregated controller sticks
    private boolean kW, kA, kS, kD, kUp, kDown, kLeft, kRight;
    long lastControllerInput;      // uptime ms, to hide the on-screen controls while a controller is used
    boolean motionActive;          // the last onMotion moved a stick past its dead zone, a trigger or the hat

    private static final int[] GAMEPAD_PROBE_KEYS = {
            KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B, KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_Y,
            KeyEvent.KEYCODE_BUTTON_L1, KeyEvent.KEYCODE_BUTTON_R1, KeyEvent.KEYCODE_BUTTON_L2, KeyEvent.KEYCODE_BUTTON_R2,
            KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_BUTTON_SELECT,
            KeyEvent.KEYCODE_BUTTON_THUMBL, KeyEvent.KEYCODE_BUTTON_THUMBR, KeyEvent.KEYCODE_BUTTON_1, KeyEvent.KEYCODE_DPAD_CENTER
    };

    static boolean isController(InputDevice d) {
        if (d == null) return false;
        int s = d.getSources();
        return (s & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (s & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    /** True for real physical gamepads/handheld controls (avoids phantom sensor devices marked only as JOYSTICK). */
    static boolean isPhysicalGamepad(InputDevice d) {
        if (d == null || d.isVirtual()) return false;
        int s = d.getSources();
        if ((s & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD) return true;
        if ((s & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK || d.getMotionRanges().isEmpty()) return false;
        for (boolean has : d.hasKeys(GAMEPAD_PROBE_KEYS)) {
            if (has) return true;
        }
        return false;
    }

    private static int keyboardBit(int code) {
        switch (code) {
            case KeyEvent.KEYCODE_K: case KeyEvent.KEYCODE_SPACE: return Native.A;
            case KeyEvent.KEYCODE_J: return Native.B;
            case KeyEvent.KEYCODE_L: return Native.X;
            case KeyEvent.KEYCODE_I: return Native.Y;
            case KeyEvent.KEYCODE_Q: return Native.L | Native.JUMP | Native.MOON;
            case KeyEvent.KEYCODE_E: return Native.R;
            case KeyEvent.KEYCODE_SHIFT_LEFT: return Native.ZL;
            case KeyEvent.KEYCODE_C: return Native.ZR;
            case KeyEvent.KEYCODE_ENTER: return Native.PLUS;
            case KeyEvent.KEYCODE_TAB: return Native.MINUS;
            case KeyEvent.KEYCODE_H: return Native.HOME;
            case KeyEvent.KEYCODE_1: return Native.UP;
            case KeyEvent.KEYCODE_2: return Native.DOWN;
            case KeyEvent.KEYCODE_3: return Native.LEFT;
            case KeyEvent.KEYCODE_4: return Native.RIGHT;
            case KeyEvent.KEYCODE_X: return Native.STICK_L;
            case KeyEvent.KEYCODE_V: return Native.STICK_R;
            default: return 0;
        }
    }

    /** True if the event was used. */
    boolean onKey(KeyEvent e) {
        boolean down = e.getAction() == KeyEvent.ACTION_DOWN;
        if (e.getAction() != KeyEvent.ACTION_DOWN && e.getAction() != KeyEvent.ACTION_UP) return false;
        int code = e.getKeyCode();
        InputDevice dev = e.getDevice();
        boolean gamepadSource = isPhysicalGamepad(dev) || (dev == null && KeyEvent.isGamepadButton(code))
                || (dev != null && !dev.isVirtual() && KeyEvent.isGamepadButton(code));
        if (gamepadSource) {
            if (code == KeyEvent.KEYCODE_BACK) code = KeyEvent.KEYCODE_BUTTON_SELECT;
            if (dev != null && isIgnoredPairedSideKey(pairedJoyCons, isJoyConLeft(dev), isJoyConRight(dev), code)) {
                return true;
            }
            if (bitFor(code) == 0) return false;
            int devId = dev != null ? dev.getId() : 0;
            applyDeviceKey(devId, code, down);
            lastControllerInput = e.getEventTime();
            return true;
        }
        switch (code) {
            case KeyEvent.KEYCODE_W: kW = down; return true;
            case KeyEvent.KEYCODE_A: kA = down; return true;
            case KeyEvent.KEYCODE_S: kS = down; return true;
            case KeyEvent.KEYCODE_D: kD = down; return true;
            case KeyEvent.KEYCODE_DPAD_UP: kUp = down; return true;
            case KeyEvent.KEYCODE_DPAD_DOWN: kDown = down; return true;
            case KeyEvent.KEYCODE_DPAD_LEFT: kLeft = down; return true;
            case KeyEvent.KEYCODE_DPAD_RIGHT: kRight = down; return true;
            default: break;
        }
        int bit = keyboardBit(code);
        if (bit == 0) return false;
        keyButtons = down ? (keyButtons | bit) : (keyButtons & ~bit);
        return true;
    }

    /** Radial dead zone + circular clamp so diagonal moves stay inside the unit circle like Wii U / macOS. */
    private static void normalizeStick(MotionEvent e, InputDevice dev, int ax, int ay, boolean invertY, float[] out) {
        int src = e.getSource();
        InputDevice.MotionRange rx = dev.getMotionRange(ax, src);
        InputDevice.MotionRange ry = dev.getMotionRange(ay, src);
        float sx = rx != null ? e.getAxisValue(ax) : 0f;
        float sy = ry != null ? e.getAxisValue(ay) : 0f;
        if (invertY) sy = -sy;
        float fx = rx != null ? rx.getFlat() : 0f;
        float fy = ry != null ? ry.getFlat() : 0f;
        float dz = Math.min(0.30f, Math.max(Math.max(fx, fy), 0.08f));
        float len = (float) Math.hypot(sx, sy);
        if (len <= dz) {
            out[0] = 0f;
            out[1] = 0f;
            return;
        }
        float mag = Math.min(1f, (len - dz) / Math.max(0.01f, 1f - dz));
        float scale = mag / len;
        out[0] = sx * scale;
        out[1] = sy * scale;
    }

    private static float triggerAxis(MotionEvent e, InputDevice dev, int axis) {
        if (dev == null) return Math.max(0f, Math.min(1f, e.getAxisValue(axis)));
        InputDevice.MotionRange r = dev.getMotionRange(axis, e.getSource());
        if (r == null) return 0f;
        float v = e.getAxisValue(axis);
        if (r.getMin() < -0.5f && r.getMax() > 0.5f) {
            v = (v - r.getMin()) / (r.getMax() - r.getMin());
        }
        float flat = Math.min(0.25f, Math.max(0f, r.getFlat()));
        if (v <= flat) return 0f;
        return Math.max(0f, Math.min(1f, (v - flat) / Math.max(0.01f, 1f - flat)));
    }

    private static boolean hasAxis(InputDevice dev, int src, int axis) {
        return dev.getMotionRange(axis, src) != null || dev.getMotionRange(axis) != null;
    }

    boolean applyDeviceMotionState(int devId, boolean hasL, float lxVal, float lyVal,
                                   boolean hasR, float rxVal, float ryVal,
                                   boolean hasLt, float ltVal, boolean hasRt, float rtVal,
                                   boolean hasHat, float hxVal, float hyVal) {
        DeviceState st = stateOf(devId);
        boolean nextL2 = hasLt ? ltVal >= (st.analogL2 ? 0.15f : 0.35f) : st.analogL2;
        boolean nextR2 = hasRt ? rtVal >= (st.analogR2 ? 0.15f : 0.35f) : st.analogR2;
        boolean hatChanged = hasHat && (hxVal != st.hatX || hyVal != st.hatY);
        boolean evActive = (hasL && (lxVal != 0f || lyVal != 0f))
                || (hasR && (rxVal != 0f || ryVal != 0f))
                || (hasLt && nextL2)
                || (hasRt && nextR2)
                || hatChanged;
        if (hasL) { st.lx = lxVal; st.ly = lyVal; }
        if (hasR) { st.rx = rxVal; st.ry = ryVal; }
        if (hasLt) st.analogL2 = nextL2;
        if (hasRt) st.analogR2 = nextR2;
        if (hatChanged) {
            st.hatX = hxVal;
            st.hatY = hyVal;
            setHat(st, KeyEvent.KEYCODE_DPAD_LEFT, hxVal < -0.5f);
            setHat(st, KeyEvent.KEYCODE_DPAD_RIGHT, hxVal > 0.5f);
            setHat(st, KeyEvent.KEYCODE_DPAD_UP, hyVal < -0.5f);
            setHat(st, KeyEvent.KEYCODE_DPAD_DOWN, hyVal > 0.5f);
        }
        recompute();
        return evActive;
    }

    /** Sticks, triggers and hat switches of a controller; true if taken (motionActive: really used; sticks
     * resting on a table jitter around their centre and send events too) */
    boolean onMotion(MotionEvent e) {
        InputDevice dev = e.getDevice();
        if (!isPhysicalGamepad(dev) || e.getAction() != MotionEvent.ACTION_MOVE) return false;
        int src = e.getSource();
        boolean hasL = hasAxis(dev, src, MotionEvent.AXIS_X) || hasAxis(dev, src, MotionEvent.AXIS_Y);
        float lxVal = 0f, lyVal = 0f;
        if (hasL) {
            normalizeStick(e, dev, MotionEvent.AXIS_X, MotionEvent.AXIS_Y, true, tmpStick);
            lxVal = tmpStick[0];
            lyVal = tmpStick[1];
        }
        boolean zrz = dev.getMotionRange(MotionEvent.AXIS_Z, src) != null && dev.getMotionRange(MotionEvent.AXIS_RZ, src) != null;
        if (!zrz) zrz = dev.getMotionRange(MotionEvent.AXIS_Z) != null && dev.getMotionRange(MotionEvent.AXIS_RZ) != null;
        int rax = zrz ? MotionEvent.AXIS_Z : MotionEvent.AXIS_RX;
        int ray = zrz ? MotionEvent.AXIS_RZ : MotionEvent.AXIS_RY;
        boolean hasR = zrz || hasAxis(dev, src, MotionEvent.AXIS_RX) || hasAxis(dev, src, MotionEvent.AXIS_RY);
        float rxVal = 0f, ryVal = 0f;
        if (hasR) {
            normalizeStick(e, dev, rax, ray, true, tmpStick);
            rxVal = tmpStick[0];
            ryVal = tmpStick[1];
        }
        boolean hasLt = hasAxis(dev, src, MotionEvent.AXIS_LTRIGGER) || hasAxis(dev, src, MotionEvent.AXIS_BRAKE);
        boolean hasRt = hasAxis(dev, src, MotionEvent.AXIS_RTRIGGER) || hasAxis(dev, src, MotionEvent.AXIS_GAS);
        float lt = hasLt ? Math.max(triggerAxis(e, dev, MotionEvent.AXIS_LTRIGGER), triggerAxis(e, dev, MotionEvent.AXIS_BRAKE)) : 0f;
        float rt = hasRt ? Math.max(triggerAxis(e, dev, MotionEvent.AXIS_RTRIGGER), triggerAxis(e, dev, MotionEvent.AXIS_GAS)) : 0f;
        boolean hasHat = hasAxis(dev, src, MotionEvent.AXIS_HAT_X) || hasAxis(dev, src, MotionEvent.AXIS_HAT_Y);
        float hx = hasHat ? e.getAxisValue(MotionEvent.AXIS_HAT_X) : 0f;
        float hy = hasHat ? e.getAxisValue(MotionEvent.AXIS_HAT_Y) : 0f;
        motionActive = applyDeviceMotionState(dev.getId(), hasL, lxVal, lyVal, hasR, rxVal, ryVal, hasLt, lt, hasRt, rt, hasHat, hx, hy);
        if (motionActive) lastControllerInput = e.getEventTime();
        return true;
    }

    private static void setHat(DeviceState st, int code, boolean down) {
        if (down) st.hatPressed.add(code);
        else st.hatPressed.remove(code);
    }

    float keyLX() { return (kD ? 1f : 0f) - (kA ? 1f : 0f); }
    float keyLY() { return (kW ? 1f : 0f) - (kS ? 1f : 0f); }
    float keyRX() { return (kRight ? 1f : 0f) - (kLeft ? 1f : 0f); }
    float keyRY() { return (kUp ? 1f : 0f) - (kDown ? 1f : 0f); }

    /** Drop everything held (the activity lost focus). */
    void reset() {
        padButtons = keyButtons = pulse = 0;
        devices.clear();
        lx = ly = rx = ry = 0;
        kW = kA = kS = kD = kUp = kDown = kLeft = kRight = false;
    }
}

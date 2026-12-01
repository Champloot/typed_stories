// Words the corn pops out. Lower case, no spaces. None of them may equal
// a shop item or a cow command (the game checks this at start).
static const char *const WORDS[] = {
    "rain", "mist", "dew", "fog", "puff", "fluff", "drizzle", "breeze", "gust",
    "sky", "blue", "sun", "star", "comet", "dawn", "dusk", "noon",
    "corn", "cob", "husk", "kernel", "silk", "seed", "sprout", "root", "leaf",
    "barn", "hay", "straw", "fence", "gate", "field", "furrow", "plough", "hoe",
    "milk", "cheese", "butter", "cream", "bucket", "pail", "stool", "bell",
    "hen", "egg", "goose", "duck", "pig", "goat", "horse", "mule", "lamb",
    "tractor", "wheel", "rake", "spade", "shed", "silo", "mill", "pond",
    "frog", "toad", "snail", "worm", "beetle", "moth", "bee", "honey", "wasp",
    "apple", "pear", "plum", "cherry", "berry", "melon", "pumpkin", "turnip",
    "carrot", "onion", "garlic", "radish", "bean", "pea", "lettuce", "cabbage",
    "soup", "bread", "pie", "jam", "toast", "porridge", "pancake", "muffin",
    "hat", "boot", "sock", "glove", "scarf", "coat", "button", "pocket",
    "whistle", "kite", "balloon", "feather", "pillow", "blanket", "nap", "yawn",
    "dream", "snore", "giggle", "wobble", "bounce", "float", "drift", "hover",
    "swirl", "twirl", "spin", "zigzag", "ripple", "splash", "sparkle", "glimmer",
    "thunder", "lightning", "rainbow", "puddle", "umbrella", "weather", "season",
    "spring", "summer", "autumn", "winter", "frost", "snow", "sleet", "hail",
    "pebble", "stone", "hill", "valley", "meadow", "brook", "river", "willow",
    "oak", "birch", "maple", "acorn", "pine", "cone", "moss", "fern", "clover",
    "daisy", "tulip", "poppy", "lily", "rose", "thistle", "nettle", "dandelion",
};
#define NWORDS ((int)(sizeof WORDS / sizeof *WORDS))

// What you type to send the cow back. One at a time, picked at random.
static const char *const SHOOS[] = {
    "shoo", "scram", "go home", "bad cow", "not today", "back off", "moo off", "nope",
};
#define NSHOOS ((int)(sizeof SHOOS / sizeof *SHOOS))

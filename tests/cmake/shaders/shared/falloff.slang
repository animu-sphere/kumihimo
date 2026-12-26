// Shared as a Slang module.
module falloff;

public float sharedFalloff(float distance) { return exp(-2 * distance * distance); }

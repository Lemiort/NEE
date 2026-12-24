// A stable, well-distributed hash of an integer in [0, 1): the PCG family's
// multiplier and output mixing. A float hash of the index would degrade
// past a few million instances and vary across drivers.
float IntegerHash(uint value) {
    uint state = value * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277802213u;
    word = (word >> 22u) ^ word;
    return float(word) * (1.0 / 4294967296.0);
}

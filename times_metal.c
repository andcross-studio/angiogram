// Counters for whoever measures; gpu_metal.m fills them itself, from its command buffers.
void (*times_told)(unsigned long long frame, double us);
unsigned long long times_frame;

/* Host fixture only. The APK uses the cgo-generated header. */
int trialSend(unsigned ip, int port, void *data, int length);
int trialRecv(unsigned *ip, int *port, void *data, int length);

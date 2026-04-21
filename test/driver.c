// Helper functions that aicc-compiled tests can call. Linked in by
// test/test.sh alongside the assembly emitted by aicc.

int ret3(void) { return 3; }
int ret5(void) { return 5; }
int add(int x, int y) { return x + y; }
int sub(int x, int y) { return x - y; }
int add6(int a, int b, int c, int d, int e, int f) {
    return a + b + c + d + e + f;
}

// Sum of the byte values at s[0]..s[n-1].
int strsum(char *s, int n) {
    int sum = 0;
    for (int i = 0; i < n; i++) sum += (unsigned char)s[i];
    return sum;
}

// Returns 1 if the two strings match for exactly `n` bytes.
int streq(char *a, char *b, int n) {
    for (int i = 0; i < n; i++)
        if (a[i] != b[i]) return 0;
    return 1;
}

// C23 #embed: expand a binary file to a comma-separated byte list.
// The fixture embed.bin holds the three bytes "ABC" (0x41, 0x42, 0x43).
// Return sum minus 100 = 0x41+0x42+0x43 - 100 = 198 - 100 = 98.

static unsigned char data[] = {
#embed "embed.bin"
};

int main(void) {
    int n = sizeof(data);
    int sum = 0;
    for (int i = 0; i < n; i++) sum += data[i];
    return sum - 100;
}

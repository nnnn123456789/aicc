// Globals and a helper function.
int count;
int values[5];

int sum(int n) {
    int s = 0;
    int i;
    for (i = 0; i < n; i = i + 1) s = s + values[i];
    return s;
}

int main() {
    values[0] = 2;
    values[1] = 4;
    values[2] = 6;
    values[3] = 8;
    values[4] = 10;
    count = 5;
    return sum(count);
}

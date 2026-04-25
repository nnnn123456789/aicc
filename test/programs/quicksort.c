// Quicksort over an int array. Stresses: recursion, swap via temp,
// pointer arithmetic, mutual base-case logic, in-place partitioning.

#include <stdio.h>

void swap(int *a, int *b) { int t = *a; *a = *b; *b = t; }

int partition(int *a, int lo, int hi) {
    int pivot = a[hi];
    int i = lo - 1;
    for (int j = lo; j < hi; j++) {
        if (a[j] < pivot) {
            i++;
            swap(&a[i], &a[j]);
        }
    }
    swap(&a[i + 1], &a[hi]);
    return i + 1;
}

void quicksort(int *a, int lo, int hi) {
    if (lo < hi) {
        int p = partition(a, lo, hi);
        quicksort(a, lo, p - 1);
        quicksort(a, p + 1, hi);
    }
}

int main(void) {
    int a[10] = { 9, 4, 7, 1, 8, 0, 3, 5, 2, 6 };
    quicksort(a, 0, 9);
    // After sort: 0,1,2,...,9. Verify ascending and return a[7]=7.
    for (int i = 1; i < 10; i++)
        if (a[i] < a[i - 1]) return 99;
    return a[7];
}

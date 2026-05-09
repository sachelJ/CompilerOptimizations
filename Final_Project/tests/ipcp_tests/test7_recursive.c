// Direct self-recursion: factorial cannot be constant-folded
int factorial(int n) {
    if (n <= 1) return 1;
    return n * factorial(n - 1);
}

int main() {
    return factorial(5);
}

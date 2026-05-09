int add2(int x) {
    return x + 2;
}

int times3(int x) {
    return x * 3;
}

int main() {
    return times3(add2(4));
}

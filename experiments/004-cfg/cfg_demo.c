#include <stdio.h>

// Macro containing a conditional branch (? :)
// Expanding this will split the basic block right where it is called
#define CLAMP(val, max) ((val) > (max) ? (max) : (val))

int analyze_score(int base, int bonus) {
    // 1. Sequential block: these arithmetic steps group into one entry block
    int total = base + bonus;
    int multiplier = 2;
    total = total * multiplier;

    // 2. Macro expansion: splits the block into True/False branches
    int score = CLAMP(total, 100);

    // 3. Loop: creates a backward edge (arrow pointing up)
    int counter = 0;
    while (counter < 3) {
        score += 5;
        counter++;
    }

    // 4. Standard if/else branch
    if (score >= 50) {
        score += 10;
    } else {
        score -= 10;
    }

    // 5. Unreachable block: visible at -O0, completely deleted at -O2
    if (0) {
        score = 9999;
    }

    return score;
}

int main(void) {
    int result = analyze_score(20, 10);
    printf("Result: %d", result);
    return 0;
}


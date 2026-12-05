/* guess - a number guessing game that reads the keyboard */
#include "kestrel.h"

#define BEST "/Documents/guess-best.txt"

static int best_score(void)
{
    char buf[16];
    int n = read_file(BEST, buf, sizeof buf - 1);
    if (n <= 0) return 0;
    buf[n < 15 ? n : 15] = 0;
    return atoi(buf);
}

int main(void)
{
    char line[32];
    int best = best_score();
    printf("I'm thinking of a number from 1 to 100. Can you guess it?\n");
    if (best) printf("(Best so far: %d %s. It's saved on the disk.)\n", best, best == 1 ? "try" : "tries");
    for (;;) {
        int secret = rand_range(1, 100), tries = 0;
        for (;;) {
            printf("Your guess: ");
            get_line(line, sizeof line);
            int g = atoi(line);
            if (g < 1 || g > 100) {
                printf("Type a number from 1 to 100 (or press Ctrl+C to quit).\n");
                continue;
            }
            tries++;
            if (g < secret) printf("Higher!\n");
            else if (g > secret) printf("Lower!\n");
            else {
                printf("Yes! It was %d. You got it in %d %s.\n", secret, tries, tries == 1 ? "try" : "tries");
                if (!best || tries < best) {
                    best = tries;
                    char s[16];
                    int n = snprintf(s, sizeof s, "%d\r\n", best);
                    if (write_file(BEST, s, n) == 0) printf("New best score! Saved to %s\n", BEST);
                }
                break;
            }
        }
        printf("Play again? (y/n) ");
        get_line(line, sizeof line);
        if (line[0] != 'y' && line[0] != 'Y') break;
    }
    printf("Thanks for playing!\n");
    return 0;
}

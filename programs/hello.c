/* hello - the classic first program */
#include "kestrel.h"

int main(int argc, char **argv)
{
    printf("Hello from a Kestrel program!\n");
    printf("I'm process %d, running in user mode with my own memory.\n", getpid());
    if (argc > 1) {
        printf("You gave me %d argument%s:", argc - 1, argc == 2 ? "" : "s");
        for (int i = 1; i < argc; i++)
            printf(" %s", argv[i]);
        printf("\n");
    }
    struct date d;
    get_date(&d);
    printf("The clock says %02d:%02d. Have a good one!\n", d.hour, d.minute);
    return 0;
}

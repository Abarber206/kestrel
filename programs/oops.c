/* oops - a program that crashes on purpose, to show that Kestrel
 * protects itself: only this program is stopped. */
#include "kestrel.h"

int main(void)
{
    printf("I'm about to do something terrible: write to address 0...\n");
    sleep_ms(800);
    volatile int *nothing = (volatile int *)0;
    *nothing = 42;
    printf("You'll never see this line.\n");
    return 0;
}

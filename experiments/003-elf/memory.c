int shared = 42;          // Public variable
static int secret = 10;   // Private variable
extern int missing;       // Variable defined somewhere else
int get_sum(void) { return shared + secret + missing; }

int main(void){
    return get_sum();
}


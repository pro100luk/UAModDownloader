// devkitA64's newlib declares flockfile()/funlockfile() in <stdio.h> but does not
// ship definitions for them. fmt >= 11 detects the declaration and calls them in
// fmt::print(FILE*, ...), which breaks linking. Provide them on top of newlib's
// own per-FILE recursive lock (the same lock stdio uses internally).
#ifdef __SWITCH__
#include <stdio.h>
#include <sys/lock.h>
#include <sys/stdio.h>

extern "C" {

// Same logic as newlib's _flockfile/_funlockfile macros in <sys/stdio.h>
// (those use a `? 0 : void-call` ternary that is not valid C++).
void flockfile(FILE* fp) {
    if (!(fp->_flags & __SSTR))
        __lock_acquire_recursive(fp->_lock);
}

void funlockfile(FILE* fp) {
    if (!(fp->_flags & __SSTR))
        __lock_release_recursive(fp->_lock);
}

} // extern "C"
#endif

namespace state {
int counter = 0;
}
int bump() { return ++state::counter; }

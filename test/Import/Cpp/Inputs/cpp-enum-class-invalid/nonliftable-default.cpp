struct Widget {
  int x;
};
int take(int a, Widget w = Widget()) {
  return a + w.x;
}
int use() {
  return take(5);
}

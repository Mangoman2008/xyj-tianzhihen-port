@Entry
@Component
struct Game {
  build() {
    Row() {
      Column() {
        XComponent({ id: 'SDL_XComponent', type: XComponentType.SURFACE, libraryname: 'SDL3' })
          .id('SDL_XComponent')
          // 键盘：系统只把按键派发给「可获取焦点且有焦点」的组件。
          // 之前没设这几项，所以 SDL 侧注册的 key 回调永远收不到事件（WASD 全哑）。
          .focusable(true)
          .defaultFocus(true)
          .focusOnTouch(true)
      }
      .width('100%')
    }
    .height('100%')
  }
}

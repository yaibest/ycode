@Entry @Component struct Index {
@ComponentV2 struct Counter { @Local @Trace count: number = 0
  constructor() {}
  build() { Text(this.message).fontSize(50) }

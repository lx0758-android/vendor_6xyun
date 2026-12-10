# device/gpu-stack Delta

## MODIFIED Requirements

### Requirement: 图形缓冲区可被 GPU 使用

图形缓冲分配结果 MUST 能被 GPU 导入并渲染。线性布局与设备声明为可用的压缩布局（AFBC）MUST 都能被 GPU 导入、采样，并在作为渲染目标时正确写入；压缩布局 MUST 只在 GPU 实际支持对应格式与布局时启用，且设备 MUST 保留线性回退，使 GPU 无法使用压缩布局时系统仍能正常显示。

#### Scenario: 分配并导入

- **WHEN** 合成器分配图形缓冲（线性或设备声明的压缩布局）并交给 GPU 使用
- **THEN** GPU 成功导入该缓冲并完成渲染，画面无错位或花屏

#### Scenario: 分配器不支持目标格式

- **WHEN** 请求的缓冲格式或布局无法由当前分配路径提供
- **THEN** 分配回退到可用格式或线性布局，合成器不崩溃，画面仍可正常输出

#### Scenario: 压缩缓冲写回

- **WHEN** 分配器按设备声明的压缩布局分配缓冲，并将其作为 GPU 渲染目标
- **THEN** GPU 成功写入该缓冲，随后作为纹理采样时颜色与几何均正确

#### Scenario: YUV 压缩缓冲采样

- **WHEN** 视频解码输出 YU08/YU10 AFBC 缓冲并交给 GPU 作为纹理
- **THEN** GPU 成功采样，颜色与线性 YUV 路径一致，不出现花屏或色度错位

#### Scenario: GPU 不支持该布局

- **WHEN** 请求的压缩布局或格式不被 GPU 实现支持
- **THEN** 该缓冲不被交给 GPU，分配回退为线性布局，合成仍能正常完成

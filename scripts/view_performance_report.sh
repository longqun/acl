#!/bin/bash

echo "=============================================================================="
echo "  CPPACL 性能报告快速查看"
echo "=============================================================================="
echo ""
echo "可用的报告文件："
echo ""
echo "1. 完整性能报告 (Markdown格式)"
echo "   文件: ./PERFORMANCE_REPORT.md"
echo "   用途: 完整的性能测试报告，包含所有数据和分析"
echo "   查看: cat PERFORMANCE_REPORT.md"
echo ""
echo "2. 性能分析报告 (文本格式)"
echo "   文件: /tmp/performance_analysis.txt"
echo "   用途: 详细的性能对比分析"
echo "   查看: cat /tmp/performance_analysis.txt"
echo ""
echo "3. 详细指标分析 (文本格式)"
echo "   文件: /tmp/detailed_metrics.txt"
echo "   用途: 深入的性能指标分析"
echo "   查看: cat /tmp/detailed_metrics.txt"
echo ""
echo "4. 可视化图表 (ASCII图表)"
echo "   脚本: /tmp/visualize_performance.sh"
echo "   用途: 直观的性能对比图表"
echo "   查看: bash /tmp/visualize_performance.sh"
echo ""
echo "5. 原始测试数据 (CSV格式)"
echo "   文件: /tmp/strategy_comparison.txt"
echo "   用途: 原始测试数据，可用于进一步分析"
echo "   查看: cat /tmp/strategy_comparison.txt | column -t -s,"
echo ""
echo "=============================================================================="
echo ""

read -p "请选择要查看的报告 (1-5, 或按回车查看主报告): " choice

case $choice in
    1|"")
        if [ -f "./PERFORMANCE_REPORT.md" ]; then
            less PERFORMANCE_REPORT.md
        else
            echo "错误: PERFORMANCE_REPORT.md 文件不存在"
        fi
        ;;
    2)
        if [ -f "/tmp/performance_analysis.txt" ]; then
            less /tmp/performance_analysis.txt
        else
            echo "错误: performance_analysis.txt 文件不存在"
        fi
        ;;
    3)
        if [ -f "/tmp/detailed_metrics.txt" ]; then
            less /tmp/detailed_metrics.txt
        else
            echo "错误: detailed_metrics.txt 文件不存在"
        fi
        ;;
    4)
        if [ -f "/tmp/visualize_performance.sh" ]; then
            bash /tmp/visualize_performance.sh | less
        else
            echo "错误: visualize_performance.sh 文件不存在"
        fi
        ;;
    5)
        if [ -f "/tmp/strategy_comparison.txt" ]; then
            echo ""
            cat /tmp/strategy_comparison.txt | column -t -s,
            echo ""
        else
            echo "错误: strategy_comparison.txt 文件不存在"
        fi
        ;;
    *)
        echo "无效的选择"
        ;;
esac


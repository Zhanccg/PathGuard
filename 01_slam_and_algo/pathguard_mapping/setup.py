from glob import glob
from setuptools import find_packages, setup

package_name = 'pathguard_mapping'

setup(
    name=package_name,
    version='0.1.0',
    packages=find_packages(exclude=['tests']),
    data_files=[
        ('share/ament_index/resource_index/packages', ['resource/' + package_name]),
        ('share/' + package_name, ['package.xml']),
        ('share/' + package_name + '/launch', glob('launch/*.launch.py')),
    ],
    install_requires=['setuptools'],
    zip_safe=True,
    maintainer='Zhanccg',
    maintainer_email='Zhanccg@users.noreply.github.com',
    description='PathGuard Phase-1 handheld RGB-D blur gate and 3-state health monitor.',
    license='BSD-3-Clause',
    entry_points={
        'console_scripts': [
            'quality_gate_node = pathguard_mapping.quality_gate_node:main',
            'health_monitor_node = pathguard_mapping.health_monitor_node:main',
        ],
    },
)
